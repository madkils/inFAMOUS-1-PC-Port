"""Where this PC keeps what the build and the game need.

Each value comes from, in order:
  1. an environment variable (PORT_RPCS3, PORT_VCVARS, PORT_NINJA, PORT_LLVM, PORT_CMAKE, PORT_PYTHON,
     PORT_MSVC, PORT_SDK)
  2. config.local.json in the project folder (Setup writes "rpcs3"; the rest only if you set them)
  3. tools-cache\\ in the project folder: the portable tools Setup downloads (tools/fetch_tools.ps1)
     and deletes after a successful build
  4. auto-detection on this PC (PATH, the default install folders). Not for the C++ headers and libraries: a Visual Studio on
     the PC is used only when it was set on purpose (1 or 2). Each version's headers are different, and only the portable
     ones are what the port is tested with

PORT_ONLY_CACHE=1 skips 2 and 4 for the build tools (only the environment variable and tools-cache
count): a test that the portable tools alone build the port.

    from port_paths import get; get("rpcs3")
    python tools/port_paths.py <key>        prints one value (for .cmd files)

Keys: rpcs3   an RPCS3 folder (rpcs3.exe), if there is one: nothing that builds or starts the game needs it
      vcvars  the vcvars64.bat of a Visual Studio 2022 (MSVC headers/libs + Windows SDK) instead of the
              portable MSVC (msvc + sdk below). Only when it is set
      msvc    the portable MSVC folder (holds VC\\Tools\\MSVC\\<version>)
      sdk     the portable Windows SDK folder (holds Include, Lib, bin)
      ninja   ninja.exe
      cmake   cmake.exe
      llvm    the LLVM folder whose bin\\clang-cl.exe and lld-link.exe build the port
      python  a Python 3.10+ python.exe (the build's own venv is made from it)
"""
import json
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(ROOT, "config.local.json")
CACHE = os.path.join(ROOT, "tools-cache")
ENV = {"rpcs3": "PORT_RPCS3", "vcvars": "PORT_VCVARS", "ninja": "PORT_NINJA", "llvm": "PORT_LLVM",
       "cmake": "PORT_CMAKE", "python": "PORT_PYTHON", "msvc": "PORT_MSVC", "sdk": "PORT_SDK"}
TOOLS = ("vcvars", "ninja", "llvm", "cmake", "python", "msvc", "sdk")
HINT = {
    "rpcs3": "an RPCS3 folder (rpcs3.exe); optional",
    "vcvars": "the portable MSVC (tools\\fetch_tools.ps1 -AcceptMsvcLicense), or the vcvars64.bat of a Visual Studio 2022",
    "ninja": "ninja.exe (tools\\fetch_tools.ps1 downloads it)",
    "llvm": "LLVM with clang-cl (tools\\fetch_tools.ps1 downloads it)",
    "cmake": "cmake.exe (tools\\fetch_tools.ps1 downloads it)",
    "python": "Python 3.10+ (tools\\fetch_tools.ps1 downloads it)",
    "msvc": "the portable MSVC (tools\\fetch_tools.ps1 -AcceptMsvcLicense)",
    "sdk": "the portable Windows SDK (tools\\fetch_tools.ps1 -AcceptMsvcLicense)",
}
# tools-cache\<dir>\.ready is written last, after a complete download and unpack
CACHED = {"ninja": ("ninja", "ninja.exe"), "llvm": ("llvm", ""), "cmake": ("cmake", os.path.join("bin", "cmake.exe")),
          "python": ("python", "python.exe"), "msvc": ("msvc", ""), "sdk": ("sdk", "")}
# What a complete copy surely holds: a virus scanner may take a program out of it later and leaves .ready where it is
HOLDS = {"ninja": ("ninja.exe",), "cmake": ("bin/cmake.exe",), "python": ("python.exe",),
         "llvm": tuple("bin/" + n + ".exe" for n in ("clang-cl", "lld-link", "llvm-lib", "llvm-ar", "llvm-ranlib", "llvm-mt", "llvm-rc")),
         "msvc": ("VC/Tools/MSVC",), "sdk": ("Include", "Lib", "bin")}
if os.name != "nt":     # the same tools by their names on Linux (docs/LINUX.md); nothing downloads them there yet
    HINT.update({k: v + ": the distribution's package, or a folder of its own (docs/LINUX.md)" for k, v in
                 {"ninja": "ninja", "cmake": "cmake 3.20 or newer", "llvm": "LLVM with clang and lld", "python": "Python 3.10 or newer"}.items()})
    CACHED.update(ninja=("ninja", "ninja"), cmake=("cmake", os.path.join("bin", "cmake")), python=("python", os.path.join("bin", "python3")))
    HOLDS.update(ninja=("ninja",), cmake=("bin/cmake",), python=("bin/python3",),
                 llvm=tuple("bin/" + n for n in ("clang", "clang++", "ld.lld", "llvm-ar", "llvm-profdata")))


# The small LLVM of the Windows download (tools/make_ready.py): enough for the game's library (tools/build_module.py), not for the engine
READY_LLVM = os.path.join(ROOT, "ready", "llvm")


def ready_llvm():
    """Its folder, when all of it is there"""
    return READY_LLVM if os.name == "nt" and all(os.path.isfile(os.path.join(READY_LLVM, "bin", n + ".exe")) for n in ("clang", "lld", "llvm-profdata")) else None


def only_cache():
    return os.environ.get("PORT_ONLY_CACHE") == "1"


def _config():
    try:
        with open(CONFIG, encoding="utf-8-sig") as f:
            return json.load(f)
    except FileNotFoundError:
        return {}


def cached(key):
    """The tools-cache copy of a tool, if it is there and complete."""
    if key not in CACHED:
        return None
    d, exe = CACHED[key]
    base = os.path.join(CACHE, d)
    if not all(os.path.exists(os.path.join(base, n)) for n in (".ready",) + HOLDS[key]):
        return None
    return os.path.join(base, exe) if exe else base


def configured(key):
    """Set on purpose for this PC (environment or config.local.json): Setup then downloads nothing for it."""
    if os.environ.get(ENV[key]):
        return True
    return not only_cache() and bool(_config().get(key))


def _vs_install():
    """The newest Visual Studio with C++ on this PC."""
    vw = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                      "Microsoft Visual Studio", "Installer", "vswhere.exe")
    if not os.path.isfile(vw):
        return None
    out = subprocess.run([vw, "-latest", "-products", "*", "-requires",
                          "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                          "-property", "installationPath", "-utf8"], stdout=subprocess.PIPE).stdout.decode("utf-8", "replace")
    lines = [ln.strip() for ln in out.splitlines() if ln.strip()]
    return lines[0] if lines else None


def _detect_ninja():
    p = shutil.which("ninja")
    if p:
        return p
    vs = _vs_install()
    if vs:
        p = os.path.join(vs, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake", "Ninja", "ninja.exe")
        if os.path.isfile(p):
            return p
    return None


def _detect_cmake():
    p = shutil.which("cmake")
    if p:
        return p
    vs = _vs_install()
    if vs:
        p = os.path.join(vs, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake", "CMake", "bin", "cmake.exe")
        if os.path.isfile(p):
            return p
    return None


def _detect_llvm():
    p = shutil.which("clang-cl")
    if p:
        return os.path.dirname(os.path.dirname(p))
    c = os.path.join(os.environ.get("ProgramFiles", r"C:\Program Files"), "LLVM")
    return c if os.path.isfile(os.path.join(c, "bin", "clang-cl.exe")) else None


def _detect_python():
    p = shutil.which("python")
    # not the Microsoft Store's "python" stand-in, which only offers to install Python
    return p if p and "WindowsApps" not in p else None


def _detect_llvm_linux():
    """The folder whose bin holds clang and ld.lld. Debian's /usr/bin/clang is a link into /usr/lib/llvm-<version>, where all of it lies."""
    p = shutil.which("clang")
    for f in (os.path.realpath(p), p) if p else ():
        d = os.path.dirname(os.path.dirname(f))
        if all(os.path.isfile(os.path.join(d, "bin", n)) for n in ("clang", "clang++", "ld.lld")):
            return d
    return None


DETECT = {"rpcs3": lambda: None, "vcvars": lambda: None, "ninja": _detect_ninja, "llvm": _detect_llvm,
          "cmake": _detect_cmake, "python": _detect_python, "msvc": lambda: None, "sdk": lambda: None}
if os.name != "nt":
    DETECT.update(llvm=_detect_llvm_linux, python=lambda: shutil.which("python3"))


def get(key, required=True):
    v = os.environ.get(ENV[key])
    if not v and not (only_cache() and key in TOOLS):
        v = _config().get(key)
    if not v:
        v = cached(key)
    if not v and not (only_cache() and key in TOOLS):
        v = DETECT[key]()
    if not v and required:
        raise SystemExit(f"port_paths: no {key} found -- {HINT[key]}. Run Setup, or set "
                         f"{ENV[key]}, or \"{key}\" in config.local.json")
    return v


def portable_msvc():
    """(msvc, sdk) when the portable MSVC + Windows SDK are to be used, else None (a Visual Studio that was set on purpose)."""
    msvc, sdk = get("msvc", required=False), get("sdk", required=False)
    if msvc and sdk:
        return msvc, sdk
    if only_cache():
        raise SystemExit("port_paths: PORT_ONLY_CACHE=1 but tools-cache has no MSVC + Windows SDK "
                         "(tools\\fetch_tools.ps1 -AcceptMsvcLicense)")
    return None


if __name__ == "__main__":
    if len(sys.argv) != 2 or sys.argv[1] not in ENV:
        sys.exit("usage: port_paths.py " + "|".join(ENV))
    print(get(sys.argv[1]))
