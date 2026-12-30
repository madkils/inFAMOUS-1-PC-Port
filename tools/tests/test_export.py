"""Does the copy that goes out (tools/publish_export.ps1) stand by itself? Nothing is built, started or downloaded; a few seconds.

    python -I tools/tests/test_export.py [<folder of the copy>]        (without one: the folder this file is in)

  scripts    every script, tool and list that the start files lead to is there: Setup.cmd -> tools/setup.ps1 -> ... -> the translators
  cmake      every file and folder that the two CMake files name is there, and every pattern in them finds something
  includes   every #include "..." of the sources the build compiles finds its file, letter by letter (Linux tells A from a)
  paths      none of these files names a folder of one certain PC
  pins       everything Setup downloads has its SHA-256 or its commit in the copy. Microsoft's C++ files have theirs in Microsoft's own list
  launcher   recomplauncher.json starts what is there and explains every code the scripts end with
Exit status: 0 = all of it holds, 1 = something is missing (each on a line).
"""
import ast
import fnmatch
import importlib.util
import json
import os
import re
import sys

ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
STARTS = ("Setup.cmd", "Play inFAMOUS.cmd")
MAYBE = ("RecompLauncher.cmd", "tools/recomplauncher.py", "Make a report.cmd", "setup.sh", "tools/setup.sh", "tools/play.sh", "tools/fetch_tools.ps1", "tools/report.ps1")
MADE = {"config.local.json", "files.json", "setup.json", "compile_commands.json", "ps3tool.py",       # written or fetched on the player's PC
        "module.json", "jobmods_manifest.json", "vsenv.json", "title.json", "copy.json"}
OUTSIDE = {"Crypto", "capstone"}                                       # asked for with "if it is there"
faults, said = [], []


def bad(what):
    if what not in faults:
        faults.append(what)


def read(p):
    with open(os.path.join(ROOT, *p.split("/")), encoding="utf-8-sig", errors="replace") as f:
        return f.read()


FILES = {}                                                             # path -> its folder's names, as they are written
for top, dirs, names in os.walk(ROOT):
    dirs[:] = [d for d in dirs if d != ".git"]
    rel = os.path.relpath(top, ROOT).replace("\\", "/")
    for n in names:
        FILES[n if rel == "." else rel + "/" + n] = 1
DIRS = {f[:i] for f in FILES for i in range(len(f)) if f[i] == "/"}
norm = lambda p: os.path.normpath(p).replace("\\", "/")


# ---------------------------------------------------------------- scripts
def modules(path):
    """the names a Python file imports, wherever the line stands; those inside try: may be missing"""
    tree = ast.parse(read(path))
    soft = {id(x) for t in ast.walk(tree) if isinstance(t, ast.Try) for b in t.body for x in ast.walk(b)}
    for n in ast.walk(tree):
        if isinstance(n, ast.Import):
            for a in n.names:
                yield a.name.split(".")[0], id(n) in soft
        elif isinstance(n, ast.ImportFrom) and n.module and not n.level:
            yield n.module.split(".")[0], id(n) in soft


def strings(path):
    """what a script names in its code, not in its comments"""
    t = read(path)
    if path.endswith(".py"):
        tree = ast.parse(t)
        docs = {id(n.body[0].value) for n in ast.walk(tree) if isinstance(n, (ast.Module, ast.FunctionDef, ast.ClassDef)) and n.body
                and isinstance(n.body[0], ast.Expr)}
        return [n.value for n in ast.walk(tree) if isinstance(n, ast.Constant) and isinstance(n.value, str) and id(n) not in docs]
    mark = "rem " if path.endswith(".cmd") else "#"
    return [l for l in t.splitlines() if not l.lstrip().lower().startswith(mark)]


def chain():
    todo = [f for f in STARTS + MAYBE if f in FILES]
    for f in STARTS:
        if f not in FILES:
            bad(f"scripts: {f} is not there")
    seen = set()
    while todo:
        f = todo.pop()
        if f in seen:
            continue
        seen.add(f)
        here = os.path.dirname(f)
        look = [here, "tools", "engine/tools", "port/tools", "titles", ""]
        for s in strings(f):
            s = s.replace("%~dp0", " ")
            for name in re.findall(r"(?<![\w*{}$.<%-])(?:[\w.-]+[\\/])*[\w-]+\.(?:ps1|py|json|sh)\b(?![\w*])", s):
                name = name.replace("\\", "/").lstrip("./")
                base = name.rsplit("/", 1)[-1]
                if base in MADE or base[0] == "_" or name.startswith(("work/", "deps/")) or s.startswith(("usage", "/* ", "GENERATED")) or "GENERATED" in s or "written by" in s:
                    continue
                hit = next((norm(os.path.join(d, name)) for d in look if norm(os.path.join(d, name)) in FILES), None)
                if hit:
                    todo.append(hit)
                elif not re.search(r"[<>]|http", s) and re.fullmatch(r"[\w./\\-]+|.*(PSScriptRoot|Join-Path|dp0|tools).*", s, re.S):
                    bad(f"scripts: {f} names {name}, which is not there")
        if f.endswith(".py"):
            for m, soft in modules(f):
                if m in sys.stdlib_module_names or m in OUTSIDE:
                    continue
                hit = next((f"{d}/{m}.py" for d in look[:-2] if f"{d}/{m}.py" in FILES), None)
                if hit:
                    todo.append(hit)
                elif not soft:
                    bad(f"scripts: {f} imports {m}, which is not there")
    said.append(f"scripts   {len(seen)} files, from {', '.join(f for f in STARTS + MAYBE if f in FILES)}")
    return seen


# ---------------------------------------------------------------- cmake
SKIP_CMAKE = re.compile(r"^\$\{(CMAKE_CURRENT_BINARY_DIR|CMAKE_BINARY_DIR|TITLE_DIR|PS3RECOMP_DLSS_SDK|PS3RECOMP_FFX_SDK|PS3RECOMP_VULKAN_INCLUDE_DIR|"
                        r"HLE_NID_TABLE|ENGINE_PPU_HEADER)|^vulkan/|^lib/|^/")


def cmake():
    n = 0
    for f in ("port/CMakeLists.txt", "engine/CMakeLists.txt"):
        if f not in FILES:
            bad(f"cmake: {f} is not there")
            continue
        here = os.path.dirname(f)
        t = re.sub(r"(?m)(^|\s)#[^\n]*", r"\1", read(f))
        t = re.sub(r"(?s)message\s*\(.*?\)\s*\n", "\n", t)
        known = {"CMAKE_CURRENT_SOURCE_DIR": here, "PS3RECOMP_DIR": "engine", "PS3_IMGUI_DIR": "engine/third_party/imgui",
                 "_rla": "engine/third_party/rl_achievements"}
        for w in re.findall(r"[^\s()\";]+", t):
            w = re.sub(r"^\$<[^/]*/FI", "", w).rstrip(">")
            w = w[3:] if w.startswith("/FI") else w
            if SKIP_CMAKE.match(w):
                continue
            p = re.sub(r"\$\{(\w+)\}", lambda m: known.get(m.group(1), m.group(0)), w)
            if "$" in p or "\\" in p or "=" in p or p.startswith("-"):
                continue
            last = p.rsplit("/", 1)[-1]
            named = p != w or re.search(r"\.(c|cpp|m|mm|py)$", last)       # (a header alone: something looked for)
            if not named or not re.fullmatch(r"[\w./*+-]+", p):
                continue
            p = norm(p if p != w else os.path.join(here, p))
            n += 1
            if "*" in p:
                if not any(fnmatch.fnmatchcase(x, p) for x in FILES):
                    bad(f"cmake: {f}: {w} finds nothing")
            elif p not in FILES and p not in DIRS:
                bad(f"cmake: {f} names {p}, which is not there")
    said.append(f"cmake     {n} files, folders and patterns")


# ---------------------------------------------------------------- includes
SOURCE = (".c", ".cpp", ".h", ".inc", ".hpp", ".mm", ".m", ".glsl")
# written by the build, or from what Setup downloads
ELSEWHERE = re.compile(r"^(ppu_recomp|spu_recomp|title_values|title_addresses|native_images|heat|ps3_xdata|slim_prelude|\w+_spu_recomp|recomp_\w+)\.h$|"
                       r"^(vulkan|SDL3?|glslang|SPIRV|vk_video|spirv_cross|nvsdk_ngx|ffx_upscale|ffx_api|ffx_framegen|sys)\b|^(d3d12|dxgi|resource)")


def includes():
    dirs = [d for d in DIRS if re.match(r"engine/(include|libs|runtime)(/|$)", d) and "/tests" not in d] + ["port", "natives", "natives/spu", "natives/main", "engine",
            "engine/third_party/imgui"] + [d for d in DIRS if re.match(r"engine/third_party/(rl_achievements|at3_standalone|lua)", d)]
    small = {f.lower(): f for f in FILES}
    n = 0
    for f in sorted(FILES):
        if not f.endswith(SOURCE) or not f.startswith(("engine/", "port/", "natives/")) or "/tests/" in f or f.startswith("engine/tests/"):
            continue
        here, t = os.path.dirname(f), re.sub(r"(?s)/\*.*?\*/", "", read(f))
        away = f.endswith((".m", ".mm")) or "/third_party/" in f         # (other systems' parts, and options that are off)
        for inc in re.findall(r'(?m)^[ \t]*#[ \t]*include[ \t]*"([^"\n]+)"', t):
            n += 1
            tries = [norm(os.path.join(d, inc)) for d in [here] + dirs]
            if any(x in FILES for x in tries) or ELSEWHERE.search(inc):
                continue
            other = next((small[x.lower()] for x in tries if x.lower() in small), None)
            if other:
                bad(f'includes: {f} asks for "{inc}", the file is written {other}')
            elif not away:
                bad(f'includes: {f} asks for "{inc}", which is not there')
    said.append(f"includes  {n} lines")


# ---------------------------------------------------------------- paths
def paths(files):
    ours = re.compile(r"(?i)^[a-z]:[\\/]+(windows|program( ?files)?\b|programdata|games\b|$)")
    for f in sorted(files):
        for s in strings(f):
            for m in re.findall(r"(?<![\w])[A-Za-z]:[\\/]+(?![nrt0\"'\s])[^\s\"'`<>|*?;,)]*", s):
                if not ours.match(m) and not re.match(r"[a-z]:/", m):
                    bad(f"paths: {f} names {m}")
    said.append(f"paths     {len(files)} scripts")


# ---------------------------------------------------------------- pins
def load(name):
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    spec = importlib.util.spec_from_file_location(name, os.path.join(ROOT, "tools", name + ".py"))
    m = importlib.util.module_from_spec(spec)
    sys.modules[name] = m
    spec.loader.exec_module(m)
    return m


def pins(files):
    h64, h40 = re.compile(r"[0-9a-f]{64}"), re.compile(r"[0-9a-f]{40}")
    ft, sf, n = load("fetch_tools"), load("sony_files"), 0
    known = set()

    def one(what, url, sha):
        nonlocal n
        n += 1
        known.add(url)
        if not h64.fullmatch(sha or ""):
            bad(f"pins: {what} has no SHA-256")
    for k, p in ft.PARTS.items():
        one(k, p["url"], p.get("sha256") or p.get("content"))
    for k, p in json.loads(read("tools/upscalers.json")).items():
        known.add(p["url"])
        if not h40.search(p["url"]):
            bad(f"pins: {k} does not name a commit")
        for i in p["files"]:
            one(f"{k}: {i['path']}", p["url"], i["sha256"])
    fw = json.loads(read("tools/firmware.json"))
    for u in fw["urls"]:
        one("the system software", u, fw["sha256"])
    for m, s in fw["modules"].items():
        one(m, "", s)
    if not (h40.fullmatch(sf.PS3TOOL["commit"]) and h40.fullmatch(sf.PS3TOOL["blob"])):
        bad("pins: ps3tool has no commit or no blob id")
    known.update(sf.PS3TOOL_URLS)
    n += 1
    for u in sf.PYCRYPTO["urls"]:
        one("pycryptodome", u, sf.PYCRYPTO["sha256"])
    # whatever else the scripts fetch: an address of a file needs a SHA-256 in the lines beside it
    for f in sorted(files):
        lines = read(f).splitlines()
        for i, l in enumerate(lines):
            for u in re.findall(r"https?://[^\s\"'`<>)]+", l):
                if re.search(r"/(releases/download|archive|zip|raw|tarball)/|raw\.githubusercontent|codeload|\.(zip|xz|gz|exe|msi|whl|7z|pup)$", u, re.I) and u not in known \
                        and not l.lstrip().startswith(("#", "rem ")):
                    n += 1
                    if not h64.search("\n".join(lines[max(0, i - 4):i + 5])) and not any(k and (k in u or u in k) for k in known) and not h40.search(u):
                        bad(f"pins: {f}, line {i + 1}: {u} has no SHA-256 beside it")
    said.append(f"pins      {n} downloads")


# ---------------------------------------------------------------- launcher
def launcher():
    j = json.loads(read("recomplauncher.json"))
    for k in ("prepare", "start"):
        for p in j[k]["program"]:
            if p not in FILES:
                bad(f"launcher: {p} is not there")
    codes = set()
    for f, rx in {"tools/setup.ps1": r"-Code (\d+)|\{ (\d\d) \}", "tools/start_game.ps1": r"-Code (\d+)|\{ (\d\d) \}", "tools/recomplauncher.ps1": r"Stop-Step (\d+)|\{ (\d\d) \}|exit (\d\d)",
                  "tools/setup_linux.py": r"(?<!\d), (\d\d)\)|, (\d\d) if|else (7\d)\)", "tools/start_linux.py": r"(?<!\d), (\d\d)\)|(8\d) if|(77) if|else (8\d)\)", "tools/setup.sh": r"stop (\d+) ",
                  "tools/recomplauncher.py": r"\((\d\d) if|else (\d\d)\)", "RecompLauncher.cmd": r"exit /b (\d+)"}.items():
        found = {x for m in re.findall(rx, read(f)) for x in ((m,) if isinstance(m, str) else m) if x and x != "0"}
        if not found:
            bad(f"launcher: no codes found in {f}")
        codes |= found
    for c in sorted(codes - set(j["exit_codes"])):
        bad(f"launcher: the scripts end with {c}, and recomplauncher.json does not say what that is")
    if j["prepare"].get("options"):
        bad("launcher: recomplauncher.json asks for something, and nothing is left to ask: the finished engine comes with the download")
    sources = read("engine/libs/video/vk_overlay.cpp")
    for s in j["settings"]:
        for v in s["defaults"]:
            if f'"{v}"' not in sources:
                bad(f"launcher: no setting {v} in the game's menu")
    said.append(f"launcher  {len(codes)} codes, {len(j['settings'])} settings")


def main():
    files = chain()
    cmake()
    includes()
    paths(files)
    launcher()
    try:
        pins(files)
    except (OSError, KeyError, AttributeError, ImportError) as e:
        bad(f"pins: could not be read: {e!r}")
    print("\n".join(said))
    for f in sorted(faults):
        print("MISSING  " + f)
    print(f"{ROOT}: " + (f"{len(faults)} thing(s) missing" if faults else "stands by itself"))
    return 1 if faults else 0


if __name__ == "__main__":
    sys.dont_write_bytecode = True
    sys.exit(main())
