"""Does the port still compile for Linux? Asked on a Windows PC, without a Linux one: clang reads every source file of the engine, the port
and the game library as it would for x86_64-linux-gnu, against a Linux system's header files, and writes nothing. It does not link and it
does not run anything: what only shows then, only a Linux PC says (docs/LINUX.md).

    python -P tools/linux_check.py [<file or part of a path> ...] [--port <work/port of a finished build>] [--sysroot DIR] [--jobs N]
                                   [--out DIR] [--isa v2] [--keep]

--sysroot  a folder with usr/include of an Ubuntu 22.04 or newer (libc6-dev, linux-libc-dev, libstdc++-11-dev and the compiler's own
           usr/lib/gcc folder). Default: PORT_LINUX_SYSROOT, "linux_sysroot" in config.local.json. Nothing is downloaded for it.
--keep     do not run CMake again: its list of the last time (after a change of a source file only)

1. CMake sets the engine up for Linux with the command of tools/linux_build.py: a wrong line in a CMake file shows here.
2. Every file of that list and every file of ours in the game library (tools/build_module.py's Linux flags) is read by the compiler. The
   translated files are left out: they are the same text on both systems, and they are large.
3. What a file only announces and uses (extern) must have a body in some file as Linux reads it, and so must every firmware function that
   engine/tools/gen_hle_nids.py puts into its table: or the program does not link. Found by reading, so "0" is a good sign and no proof.
4. Names of included files are compared letter by letter: Windows finds "Cellgcm.h" where the file is cellGcm.h, Linux does not.
The end code is 0 when all of them hold.
"""
import argparse
import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import build_module as bm
import linux_build
import port_paths
from rebuild import SDL3

IS_WIN = os.name == "nt"
ENGINE = os.path.join(ROOT, "engine")
fwd = lambda p: p.replace("\\", "/")


def settings(port):
    """config.local.json of this checkout, else of the one the finished build belongs to (a second checkout has none)"""
    for d in (ROOT, os.path.dirname(os.path.dirname(port))):
        p = os.path.join(d, "config.local.json")
        if os.path.isfile(p):
            with open(p, encoding="utf-8-sig") as f:
                return json.load(f), d
    return {}, ROOT


def write(path, text):
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    return path


def cross_files(out, t, sysroot, deps):
    """The CMake file that says "for Linux", and an SDL3 package made of its headers alone (they are the same on every system)"""
    chain = write(os.path.join(out, "linux-x64.cmake"),
                  "set(CMAKE_SYSTEM_NAME Linux)\nset(CMAKE_SYSTEM_PROCESSOR x86_64)\n"
                  f'set(CMAKE_C_COMPILER "{fwd(t["cc"])}")\nset(CMAKE_CXX_COMPILER "{fwd(t["cxx"])}")\n'
                  "set(CMAKE_C_COMPILER_TARGET x86_64-linux-gnu)\nset(CMAKE_CXX_COMPILER_TARGET x86_64-linux-gnu)\n"
                  f'set(CMAKE_SYSROOT "{fwd(sysroot)}")\nset(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)\n'
                  "set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)\n")
    sdl = os.path.join(out, "sdl3")
    os.makedirs(sdl, exist_ok=True)
    write(os.path.join(sdl, "SDL3Config.cmake"),
          "set(SDL3_FOUND TRUE)\nif(NOT TARGET SDL3::SDL3)\n  add_library(SDL3::SDL3 INTERFACE IMPORTED)\n"
          f'  set_target_properties(SDL3::SDL3 PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "{fwd(os.path.join(deps, SDL3, "include"))}")\nendif()\n')
    return chain, sdl


def configure(out, port, sysroot, deps):
    """compile_commands.json of a Linux build of the engine"""
    build = os.path.join(out, "build")
    os.makedirs(build, exist_ok=True)
    if IS_WIN:
        b = os.path.join(port_paths.get("llvm"), "bin")
        t = {"cc": os.path.join(b, "clang.exe"), "cxx": os.path.join(b, "clang++.exe"), "cmake": port_paths.get("cmake"), "ninja": port_paths.get("ninja")}
        chain, sdl = cross_files(out, t, sysroot, deps)
        gl = next((p for p in (os.path.join(deps, n, "lib", "cmake", "glslang") for n in ("glslang-install-linux", "glslang-install", "glslang-install-mt"))
                   if os.path.isdir(p)), "")
        os.environ.update(PORT_SDL3_DIR=sdl, PORT_GLSLANG_DIR=gl)
        more = ["-DCMAKE_TOOLCHAIN_FILE=" + fwd(chain)]
    else:
        t, more = linux_build.tools(), []
    from vsenv import forget_cmake
    forget_cmake(build)
    cmd = linux_build.configure_cmd(t, ROOT, ENGINE, port, build, deps, sys.executable) + ["-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"] + more
    r = subprocess.run(cmd, env=linux_build.environment(), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    said = r.stdout.decode("utf-8", "replace")
    write(os.path.join(out, "configure.log"), " ".join(cmd) + "\n" + said)
    if r.returncode:
        sys.exit("CMake cannot set the port up for Linux:\n" + said[-3000:])


def words(command):
    """A command line taken apart as the system it was written on does it"""
    if not IS_WIN:
        return shlex.split(command)
    import ctypes
    n, split = ctypes.c_int(), ctypes.windll.shell32.CommandLineToArgvW
    split.restype, split.argtypes = ctypes.POINTER(ctypes.c_wchar_p), (ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_int))
    return list(split(command, ctypes.byref(n))[:n.value])


def engine_units(out):
    """[(file, command as a list, folder)] of the engine and the port, without what the build writes itself and the tests"""
    build = os.path.join(out, "build")
    with open(os.path.join(build, "compile_commands.json"), encoding="utf-8") as f:
        for e in json.load(f):
            src = os.path.normpath(os.path.join(e["directory"], e["file"]))
            if fwd(src).lower().startswith(fwd(build).lower() + "/") or "/tests/" in fwd(src):
                continue
            args, skip = [], False
            for w in words(e["command"]):
                if skip or w in ("-c", "-MD", "-MMD"):
                    skip = False
                elif w in ("-o", "-MF", "-MT", "-MQ"):
                    skip = True
                else:
                    args.append(w)
            if os.path.basename(src).startswith("ppu_") and "/runtime/ppu/" in fwd(src) and not any("engine_include" in x for x in args):
                continue                         # a second time, for the engine's own little test program: its header is made by that build
            yield src, args, e["directory"]


def module_units(port, isa, sysroot):
    """The same for our own files in the game library"""
    a = argparse.Namespace(lift_opt="-O2;-march=x86-64-v3;-fno-stack-protector", kit="check", pgo="", xdata=None, no_direct=False, static=[],
                           spu_arch="-march=x86-64-v3;-fno-stack-protector;-DSPU_LS_FASTPATH=1;-DSPU_FLOAT_RZ_ONLY=1")
    if isa == "v2":
        a.lift_opt, a.spu_arch = (v.replace("x86-64-v3", "x86-64-v2") for v in (a.lift_opt, a.spu_arch))
    b = os.path.join(port_paths.get("llvm"), "bin") if IS_WIN else ""
    cc = [os.path.join(b, "clang.exe"), "--target=x86_64-linux-gnu", "--sysroot=" + fwd(sysroot)] if IS_WIN else [linux_build.tools()["cc"]]
    for group, src in bm.sources(port, ENGINE, "linux", isa):
        if bm.is_ours(src, port):
            yield src, cc + bm.linux_flags(group, port, ENGINE, a, src) + [src], port


def read_one(unit):
    src, args, folder = unit
    r = subprocess.run(args + ["-fsyntax-only", "-ferror-limit=40", "-Wno-everything", "-Werror=implicit-function-declaration", "-Werror=int-conversion",
                               "-Werror=incompatible-function-pointer-types", "-Werror=return-type", "-Werror=nonportable-include-path"],
                       cwd=folder, capture_output=True, text=True, errors="replace")
    return src, r.returncode, r.stderr


MARK = re.compile(r'^# \d+ "((?:[^"\\]|\\.)*)"')
PIECE = re.compile(r'"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'|[A-Za-z_]\w*|[{}();=\[\],]|\d[\w.]*')
# a template with all its bodies elsewhere, members of a structure by the same name, a header's own unused example; "environ": the C library's
# last three: the bodies come with the translated code, which is not read here
KNOWN = {"byte_swap", "function_table", "function_table_count", "g_base", "environ", "size_t", "g_spu_float_rz", "g_spu_rz_bad", "g_spu_rz_ops"}
NOT_A_NAME = {"__attribute__", "__typeof__", "__declspec", "__asm__", "asm", "alignas", "_Alignas", "decltype", "noexcept", "static_assert", "_Static_assert", "operator"}


def top_level(text):
    """What a file says at its top level, for names only: (functions and variables with a body or a place, those only announced, those of
    this file alone, every name used inside of functions)"""
    have, told, own, used, types = set(), {}, set(), set(), set()
    stack, line = [], []                                   # stack: True = a namespace or extern "C", its inside is top level, too
    for m in PIECE.finditer(text):
        w = m.group()
        if stack and not stack[-1]:
            if w in "{}":
                stack.append(False) if w == "{" else stack.pop()
            elif w[0].isalpha() or w[0] == "_":
                used.add(w)
            continue
        if w == "}" and stack:
            stack.pop()
            line = []
        elif w not in "{;":
            line.append(w)
        else:
            if w == "{":
                space = "(" not in line and ("namespace" in line or line == ["extern", '"C"'])
                stack.append(space)
                if space:
                    line = []
                    continue
            head = line[2:] if line[:2] == ["extern", '"C"'] else line
            head = [x for k, x in enumerate(head) if not (x in "()" and (head[k - 1:k] == ["("] or head[k + 1:k + 2] == [")"])
                                                          and re.match(r"[A-Za-z_]", head[k + 1] if x == "(" and head[k + 2:k + 4] == [")", "("]
                                                                       else head[k - 1] if x == ")" and head[k - 2:k - 1] == ["("] and head[k + 1:k + 2] == ["("] else "."))]
            flat, depth, first = [], 0, None                # the words outside of brackets; the name before the first bracket
            for k, x in enumerate(head):
                if x in "([":
                    if not depth and first is None and x == "(" and k and re.match(r"[A-Za-z_]", head[k - 1]) and head[k - 1] not in NOT_A_NAME:
                        first = head[k - 1]
                    depth += 1
                elif x in ")]":
                    depth -= 1
                elif not depth and x not in NOT_A_NAME:
                    flat.append(x)
            if w == ";" and "typedef" in head:
                types.update(head)
            elif w == ";" and "=" not in flat:
                if head:
                    if first and any(x[0].isdigit() and head[k - 1] in "(," for k, x in enumerate(head)):
                        have.update(x for x in flat[1:] if re.match(r"[A-Za-z_]", x))       # ImVec4 grey(1, 1, 1, 1);
                    elif first and "static" in head:
                        own.add(first)
                    elif first:
                        told.setdefault(first, "weak" in head)
                    elif "extern" in line[:1]:
                        for x in [f for f in flat if re.match(r"[A-Za-z_]", f)][-1:]:
                            told.setdefault(x, "weak" in head)
                    elif len(flat) > 1 and not {"struct", "class", "union", "enum", "using"} & {flat[0]} or len(flat) > 2:
                        (own if "static" in flat else have).update(x for x in flat[1:] if re.match(r"[A-Za-z_]", x))
            elif "=" in flat:
                for part in " ".join(flat).split(" , "):        # int a = 1, b, c = 2;
                    n = [f for f in part.partition(" = ")[0].split() if re.match(r"[A-Za-z_]", f)]
                    (own if "static" in flat else have).update(n[-1:])
                used.update(x for x in head if re.match(r"[A-Za-z_]", x))
            elif first:
                (own if "static" in flat else have).add(first)
            # struct { .. } name;  the name comes after the braces, and "static" or "typedef" before them
            line = ["int"] + [x for x in ("static", "extern", "typedef") if x in flat] if w == "{" and not first and "=" not in flat else []
    return have, {n: w for n, w in told.items() if n not in types}, own, used


def bodies(units, out):
    """[what the link on Linux would miss]: names our own files announce and use and that no file gives a body for Linux, and functions of the
    firmware table without one. By reading, not by linking: a name in a macro of the assembler, for example, is not seen."""
    table = os.path.join(out, "ppu_hle_nids.cpp")
    r = subprocess.run([sys.executable, os.path.join(ENGINE, "tools", "gen_hle_nids.py"), "--out", table, "--all"], capture_output=True, text=True, errors="replace")
    if r.returncode:
        return ["gen_hle_nids.py: " + (r.stderr or r.stdout)[-300:]]
    with open(table, encoding="utf-8") as f:
        wanted = {n: "the firmware table" for n in re.findall(r'ps3_hle_register(?:_ctx)?\(0x[0-9A-Fa-f]+u?,\s*"([^"]+)"', f.read())}
    have = set()
    for src, args, folder in units:
        if "/runtime/host/" in fwd(src):
            continue                                   # a library of the engine's own test program
        p = subprocess.run(args + ["-E", "-w"], cwd=folder, capture_output=True, text=True, errors="replace")
        ours, text = False, []
        for l in p.stdout.splitlines():
            m = MARK.match(l)
            if m:
                f = os.path.normcase(os.path.abspath(os.path.join(folder, m.group(1).replace("\\\\", "\\"))))
                ours = f.startswith((os.path.normcase(ROOT) + os.sep, os.path.normcase(out) + os.sep))
            elif ours and not l.startswith("#"):
                text.append(l)
        h, told, own, used = top_level("\n".join(text))
        have |= h
        for n, weak in told.items():
            if n in used and n not in h and n not in own and not weak and n not in KNOWN:
                wanted.setdefault(n, os.path.relpath(src, ROOT))
    return sorted(f"{n} ({fwd(w)})" for n, w in wanted.items() if n not in have)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("files", nargs="*")
    ap.add_argument("--port", default=os.path.join(ROOT, "work", "port"))
    ap.add_argument("--sysroot", default=os.environ.get("PORT_LINUX_SYSROOT"))
    ap.add_argument("--out", default=os.path.join(ROOT, "work", "linux-check"))
    ap.add_argument("--jobs", type=int, default=1)
    ap.add_argument("--isa", default="v3", choices=("v3", "v2"))
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    a.port, a.out = os.path.abspath(a.port), os.path.abspath(a.out)
    cfg, owner = settings(a.port)
    a.sysroot, deps = a.sysroot or cfg.get("linux_sysroot", ""), cfg.get("deps") or os.path.join(owner, "deps")
    if IS_WIN and not os.path.isfile(os.path.join(a.sysroot, "usr", "include", "stdio.h")):
        sys.exit("linux_check: no Linux header files (--sysroot, see --help)")
    os.makedirs(a.out, exist_ok=True)
    t0 = time.time()
    if not a.keep or not os.path.isfile(os.path.join(a.out, "build", "compile_commands.json")):
        configure(a.out, a.port, a.sysroot, deps)
        print(f"CMake sets the port up for Linux ({time.time() - t0:.0f} s)", flush=True)
    units = list(engine_units(a.out)) + list(module_units(a.port, a.isa, a.sysroot))
    todo = [u for u in units if not a.files or any(fwd(n).lower() in fwd(os.path.relpath(u[0], ROOT)).lower() for n in a.files)]
    bad, log = 0, []
    with concurrent.futures.ThreadPoolExecutor(max(1, a.jobs)) as pool:
        for src, code, said in pool.map(read_one, todo):
            if code:
                bad += 1
                lines = [l for l in said.splitlines() if "error:" in l]
                print(f"{fwd(os.path.relpath(src, ROOT))}: {len(lines)} error(s)")
                for l in lines[:8]:
                    print("    " + fwd(l).replace(fwd(ROOT) + "/", "")[:240], flush=True)
                log.append(f"### {src}\n{said}\n")
    write(os.path.join(a.out, "errors.txt"), "\n".join(log))
    holes = [] if a.files else bodies([u for u in units if "natives" not in fwd(u[0]).split("/")], a.out)
    if holes:
        print(f"announced and used, but without a body for Linux ({len(holes)}):\n    " + "\n    ".join(holes[:60]))
    print(f"{len(todo)} files read as Linux reads them, {bad} with errors" + ("" if a.files else f", {len(holes)} names without a body")
          + f" ({time.time() - t0:.0f} s)")
    sys.exit(1 if bad or holes else 0)


if __name__ == "__main__":
    main()
