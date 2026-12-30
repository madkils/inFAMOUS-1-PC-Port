"""ready/: what the Windows download brings along finished, so that a player needs no build tools and nothing of Microsoft.

    python -I tools/make_ready.py --tools <folder with the archives of TOOLS> [--engine work/port/build] [--out work/ready]

  ready/engine   the engine (InfamousRecomp.exe, one program for every edition of the game), SDL3, and the makers' files for DLSS and FSR 3.1.
                 No translated code is in it. That is the game's library, which the player's PC makes from the player's own copy
  ready/llvm     the small part of LLVM that compiles that library: clang, lld, llvm-profdata, clang's own headers for x86. The library needs no
                 header and no library of Windows (tools/build_module.py)
  ready/python   python.org's embeddable Python with pycryptodome, for the port's scripts
  ready/files.json   every file with its size and SHA-256: Setup sees by it when a virus scanner took one away

The release puts ready/ into the zip. The three archives are the ones of the inFAMOUS 2 port's release, or of their makers; they are taken
only with the hash that is written down here. Nothing is downloaded: where to get what is missing is said.
Exit status: 0 = made, 1 = not (it says why).
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import sys
import tarfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OURS = "https://github.com/SamiEnazi/infamous2-port/releases/download/"
TOOLS = (
    dict(name="llvm-22.1.8-slim-win-x64.tar.xz", to="llvm", url=OURS + "v0.6.1/llvm-22.1.8-slim-win-x64.tar.xz",
         sha256="109482e22835be89638ddcff25fdb94f45ca5dfcb2989d63f7d3c44732966e0f"),
    dict(name="python-3.13.17-embed-amd64.zip", to="python", url="https://www.python.org/ftp/python/3.13.17/python-3.13.17-embed-amd64.zip",
         sha256="9e35319bffedab8b36ad44d8f377cb4f1733bcec257a0b6d04d94f01486ddb38"),
    dict(name="pycryptodome-4.3.0-cp39-abi3-win_amd64.whl", to="python/Lib/site-packages", url=OURS + "v0.6.0/pycryptodome-4.3.0-cp39-abi3-win_amd64.whl",
         sha256="195c9d781905605b3b9de8567c47986a9d0ee513566b5150eb9400692465b610"),
)
ENGINE = ("InfamousRecomp.exe", "SDL3.dll", "nvngx_dlss.dll", "nvngx_dlss_LICENSE.txt", "amd_fidelityfx_loader_vk.dll", "amd_fidelityfx_upscaler_vk.dll", "amd_fidelityfx_framegeneration_vk.dll", "amd_fidelityfx_LICENSE.md")
MUST = ("engine/InfamousRecomp.exe", "engine/SDL3.dll", "llvm/bin/clang.exe", "llvm/bin/lld.exe", "llvm/bin/llvm-profdata.exe", "python/python.exe")
LICENSES = (("SDL3-3.4.22/LICENSE.txt", "SDL3_LICENSE.txt"), ("glslang-src/LICENSE.txt", "glslang_LICENSE.txt"))     # in deps -> beside the engine: glslang is in the program
SCRIPTS = tuple("engine/tools/%s.py" % n for n in ("ppu_engine_header", "ppu_lifter", "ppu_fastpath", "gen_hle_nids", "nid_database"))      # that write a part of the engine
SOURCE = re.compile(r"\.(c|cc|cpp|cxx|h|hh|hpp|hxx|inc|inl|def|rc|ico|glsl|comp|vert|frag|py|cmake|json|ttf|bin|spv|S|asm)$|(^|/)CMakeLists\.txt$")


def engine_from(root):
    """One hash over what the engine is made from in this folder of the port, with either kind of line ends"""
    h, found = hashlib.sha256(), []
    for top in ("engine", "port"):
        for d, sub, files in os.walk(os.path.join(root, top)):
            sub[:] = [n for n in sub if n not in ("tests", "docs", "__pycache__", ".github", "config", "examples", "tools", "scratch", "templates", "wave")]
            found += [os.path.relpath(os.path.join(d, f), root).replace("\\", "/") for f in files]
    found = [f for f in found if SOURCE.search(f)] + ["titles/BCUS98119.json", *SCRIPTS]
    for f in sorted(found):
        with open(os.path.join(root, *f.split("/")), "rb") as b:
            h.update(f.encode() + b"\n" + hashlib.sha256(b.read().replace(b"\r\n", b"\n")).digest())
    return h.hexdigest()


def imports(data):
    """The names of the DLLs that a 64-bit Windows program asks for at its start"""
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    sections, size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    table = struct.unpack_from("<I", data, pe + 24 + 112 + 8)[0]
    rows = [struct.unpack_from("<IIII", data, pe + 24 + size + 40 * i + 8) for i in range(sections)]

    def at(rva):
        return next(rva - va + raw for vsize, va, rawsize, raw in rows if va <= rva < va + max(vsize, rawsize))
    names, o = [], at(table)
    while (rva := struct.unpack_from("<I", data, o + 12)[0]):
        n = at(rva)
        names.append(data[n:data.index(b"\0", n)].decode("ascii"))
        o += 20
    return names


OF_WINDOWS = re.compile(r"^(api-ms-win-.*|kernel32|user32|gdi32|advapi32|shell32|ole32|oleaut32|winmm|dbghelp|ws2_32|setupapi|version|imm32|psapi|shlwapi|bcrypt|crypt32|"
                        r"wtsapi32|dxgi|d3d12|hid|cfgmgr32|avrt|powrprof|dwmapi|uxtheme|iphlpapi|ntdll|vulkan-1)(\.dll)?$", re.I)


def look_at(name, data):
    """What is wrong with this program for another PC, or "" """
    if name == "InfamousRecomp.exe":
        foreign = [n for n in imports(data) if not OF_WINDOWS.match(n) and n.lower() != "sdl3.dll"]
        if foreign:
            return "it asks for " + ", ".join(foreign) + ", which is neither part of Windows nor in ready/engine. (tools/build_deps.py makes glslang with the static C runtime)"
        for text in (data, data.replace(b"\0", b"")):                       # (the second: wide characters)
            for x in re.finditer(rb"[A-Za-z]:[\\/](?:Users|Projects|Program Files|home)[\\/][ -~]{0,120}", text):
                return "a folder of this PC is in it: " + x[0].decode("ascii", "replace")
    return ""


def stop(text):
    print("NOT MADE: " + text)
    sys.exit(1)


def make(a):
    out = os.path.abspath(a.out)
    for t in TOOLS:
        path = os.path.join(a.tools, t["name"])
        if not os.path.isfile(path):
            stop(f"there is no {t['name']} in {a.tools}. It is at {t['url']}")
        with open(path, "rb") as f:
            if hashlib.file_digest(f, "sha256").hexdigest() != t["sha256"]:
                stop(f"{path} is not the file that this port knows")
    if os.path.exists(out):
        if not os.path.isfile(os.path.join(out, "files.json")) and os.listdir(out):
            stop(f"{out} is there and was not made by this script")
        shutil.rmtree(out)
    engine = os.path.join(out, "engine")
    os.makedirs(engine)
    for n in ENGINE:
        if not os.path.isfile(os.path.join(a.engine, n)):
            stop(f"there is no {n} in {a.engine}. Build the engine with the SDKs of tools/upscalers.json")
        shutil.copyfile(os.path.join(a.engine, n), os.path.join(engine, n))
        with open(os.path.join(engine, n), "rb") as f:
            wrong = look_at(n, f.read())
        if wrong:
            stop(f"{n}: {wrong}")
    for src, n in LICENSES:
        shutil.copyfile(os.path.join(a.deps, *src.split("/")), os.path.join(engine, n))
    for t in TOOLS:
        to = os.path.join(out, *t["to"].split("/"))
        os.makedirs(to, exist_ok=True)
        path = os.path.join(a.tools, t["name"])
        if path.endswith(".tar.xz"):
            with tarfile.open(path) as z:
                z.extractall(to, filter="data")
        else:
            with zipfile.ZipFile(path) as z:
                z.extractall(to)
    for n in os.listdir(os.path.join(out, "python")):
        if n.endswith("._pth"):                                                # with it Python looks nowhere but into its own zip
            os.remove(os.path.join(out, "python", n))
    files = {}
    for d, _, names in os.walk(out):
        for n in names:
            with open(os.path.join(d, n), "rb") as f:
                files[os.path.relpath(os.path.join(d, n), out).replace("\\", "/")] = [os.path.getsize(os.path.join(d, n)), hashlib.file_digest(f, "sha256").hexdigest()]
    gone = [n for n in MUST if n not in files]
    if gone:
        stop("missing: " + ", ".join(gone))
    try:
        with open(os.path.join(a.engine, "engine-from.txt"), encoding="utf-8") as f:
            made_from = f.read().strip()
    except OSError:
        stop(f"{a.engine} does not say what its engine was made from: build it with tools/rebuild.py --only engine")
    with open(os.path.join(out, "files.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump({"engine_from": made_from, "files": dict(sorted(files.items()))}, f, indent=1)
        f.write("\n")
    print(f"{out}: {len(files)} files, {sum(n for n, _ in files.values()) / 1e6:.0f} MB" +
          ("" if made_from == engine_from(ROOT) else "\nThe engine is not made from the files that are in this folder now: no release will take it"))


def main():
    config = {}
    if os.path.isfile(os.path.join(ROOT, "config.local.json")):
        with open(os.path.join(ROOT, "config.local.json"), encoding="utf-8-sig") as f:
            config = json.load(f)
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--tools", required=True)
    p.add_argument("--engine", default=os.path.join(ROOT, "work", "port", "build"))
    p.add_argument("--deps", default=config.get("deps") or os.path.join(ROOT, "deps"))
    p.add_argument("--out", default=os.path.join(ROOT, "work", "ready"))
    make(p.parse_args())


if __name__ == "__main__":
    main()
