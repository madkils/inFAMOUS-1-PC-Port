"""Build the port from the player's own executable.

    python tools/rebuild.py [--title BCUS98119 | --title-file work/edition/title.json] [--from STEP | --only STEP]

Steps: inputs, ppu, firmware, spu, jobs (the translation), engine (InfamousRecomp.exe), module (InfamousGame.dll).
Everything it writes goes to work/port, which is never committed. This game's facts come from
titles/<id>.json; nothing in here knows an address.
--title-file: what tools/edition.py wrote for another edition's program. Where its addresses are not the American ones, the port is
built from work/edition/src, a copy of engine/, natives/ and port/ with this program's addresses in it.

config.local.json may name "python" and "deps" (default: work/venv, else the Python that runs this, and deps/ in this folder),
and the tools tools/port_paths.py looks for (vcvars, llvm, cmake, ninja). "dlss" and "fidelityfx" name NVIDIA's DLSS SDK and AMD's
FidelityFX SDK 2.4.0 (default: dlss and fidelityfx-sdk-2.4.0 in deps; docs/RESOLUTION.md). Without them the port builds as well, with
FSR 1 and FSR 2.2 only.
Run it behind the shared lock: tools/with_lock.ps1.
"""
import argparse
import concurrent.futures as cf
import glob
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
ENGINE = os.path.join(ROOT, "engine")
SOURCES = ROOT   # where the engine/ and natives/ that the game's library is compiled from lie
READY = os.path.join(ROOT, "ready", "engine")     # the finished engine of a release, for Windows
WORK = os.path.join(ROOT, "work")
PORT = os.path.join(WORK, "port")
LOGS = os.path.join(WORK, "logs")
ELF = os.path.join(ROOT, "eboot", "EBOOT.elf")
FW = os.path.join(ROOT, "firmware")
STEPS = ("inputs", "firmware", "ppu", "spu", "jobs", "engine", "module")
BUILD = os.environ.get("PORT_BUILD") or os.path.join(PORT, "build")   # (another folder: a build to compare with, tools/train.ps1)
SDL3 = "SDL3-3.4.22"
FIRMWARE = (("liblv2", "0x30000000"), ("libsysmodule", "0x30180000"), ("libsre", "0x30100000"))
BUILD_JOBS = os.environ.get("PORT_JOBS") or str(max(1, (os.cpu_count() or 8) - 4))
VA_OFFSET = 0x10000   # guest address = file offset + this, for the code segment

# The PPU lifter's fast forms (engine/tools/ppu_lifter.py and ppu_fastpath.py say what each does). PPU_SO_ZERO holds only
# for code that never sets XER[SO] and never reads a CR SO bit: checked for this game, no such instruction in it (step_ppu
# checks it again). PORT_LIFT_FAST=0 = the plain forms; one of them =0 in the environment = that one off.
FAST = ("PPU_NV_LOCALS", "PPU_MM", "PPU_DRAIN_ELIDE", "PPU_SO_ZERO", "PPU_VMX_SSE", "PPU_FP_ONE_NAN", "PPU_VMX_FAST",
        "PPU_ST_LEAN", "PPU_XTAIL", "PPU_XINLINE", "PPU_TLS_CONSTINIT", "PPU_VMX_CLEAN", "PPU_VMX_INT", "PPU_FP_SINGLE",
        "PPU_FP_CVT", "PPU_ST_PMAP", "PPU_MOVBE", "PPU_TOC_FOLD", "PPU_ST_CMPB", "PPU_ST_RUNS",
        "PPU_LEAN_MEM", "PPU_DRAIN_NONE", "PPU_ICALL_INLINE", "PPU_ATOMIC_PURE")
# The same for the SPU lifter (engine/tools/spu_lifter.py), for the game's own SPU code. PORT_SPU_FAST=0 = the plain forms.
# Not SPU_LIFT_API_DIRECT: the engine knows only the addresses of inFAMOUS 2's job manager (s_api_pcs, spu_channels.c).
FAST_SPU = ("SPU_LIFT_MERGE_CHUNKS", "SPU_LIFT_CONST_BI", "SPU_LIFT_GETPC_BI", "SPU_LIFT_GROUP_ENTRY")

cfg = {}
if os.path.isfile(os.path.join(ROOT, "config.local.json")):
    with open(os.path.join(ROOT, "config.local.json"), encoding="utf-8") as f:
        cfg = json.load(f)
DEPS = cfg.get("deps") or os.path.join(ROOT, "deps")
DLSS = cfg.get("dlss") or os.path.join(DEPS, "dlss")
FFX = cfg.get("fidelityfx") or os.path.join(DEPS, "fidelityfx-sdk-2.4.0")
VENV = os.path.join(WORK, "venv", "Scripts" if os.name == "nt" else "bin", "python" + (".exe" if os.name == "nt" else ""))
PY = cfg.get("python") or (VENV if os.path.isfile(VENV) else sys.executable)   # only Python's own library is needed


WRITE_LOCK = threading.Lock()


class StepError(Exception):
    pass


def fast(names, switch):
    """The environment that turns these lifter options on, except where the caller's environment says otherwise."""
    return {} if os.environ.get(switch) == "0" else {n: os.environ.get(n, "1") for n in names}


def write_if_new(path, text):
    """The same text keeps its file and its time (nothing compiles again). Two steps side by side may ask for the same file."""
    with WRITE_LOCK:
        if os.path.isfile(path):
            with open(path, encoding="utf-8") as f:
                if f.read() == text:
                    return
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)


def edition(path, absent=frozenset()):
    """The title file of another edition's program. What tools/edition.py finds is found again each time: a new version of the port has other
    sources, and so has the program they are made for. absent: functions that its translation does not have (step_module)."""
    global SOURCES
    import edition as ed
    path = os.path.join(ROOT, path)
    with open(path, encoding="utf-8") as f:
        t = json.load(f)
    check_program(t)
    folder = os.path.dirname(path)
    try:
        e = ed.Edition(ELF, t["title_id"], absent=absent)
        t = e.write(folder)
    except ed.Unusable as x:
        raise StepError(str(x))
    t["folder"] = folder
    if "sources" in t:
        SOURCES = os.path.join(folder, t["sources"])
        t["mirror"], t["untranslated"] = lambda: e.mirror(SOURCES), e.untranslated
        t["mirror"]()
    return t


def beside(t, name):
    """A list that the title file names: beside it, or one of titles/"""
    p = os.path.join(t.get("folder", ""), name)
    return p if "folder" in t and os.path.isfile(p) else os.path.join(ROOT, "titles", name)


def spu_natives():
    """{module: [addresses]}: the SPU functions natives/spu/*.c take over (their SPU_NATIVE lines, native.h)."""
    out = {}
    for f in sorted(glob.glob(os.path.join(SOURCES, "natives", "spu", "*.c"))):
        with open(f, encoding="utf-8") as h:
            for m in re.finditer(r"^SPU_NATIVE\(\s*(\w+)\s*,\s*(0x[0-9A-Fa-f]+)\s*,", h.read(), re.M):
                out.setdefault(m.group(1), []).append(m.group(2))
    return out


def lift_spu_env(t):
    """The SPU lifter's environment: its fast forms, a hook at every function that has a PC version, and where the title says
    its computed branches go."""
    env = fast(FAST_SPU, "PORT_SPU_FAST")
    path = os.path.join(PORT, "out", "spu_natives.txt")
    write_if_new(path, "".join(f"{m} {' '.join(a)}\n" for m, a in sorted(spu_natives().items())))
    env["SPU_NATIVE_FILE"] = path
    if t.get("spu_branches") and os.environ.get("PORT_SPU_FAST") != "0":
        env["SPU_LIFT_BI_TARGETS"] = beside(t, t["spu_branches"])
    return env


def write_native_images():
    """native_images.h: the image number this build gave every translated SPU module, by the module's name"""
    ids = {}
    for f in ("jobmods_register.c", "relocmods_register.c", "spu_workloads.c"):
        with open(os.path.join(PORT, "spu", f), encoding="utf-8") as h:
            for m in re.finditer(r"spu_begin_image\((\d+)\);\s*(\w+?)_spu_recomp_register", h.read()):
                ids[m.group(2)] = int(m.group(1))
    missing = sorted(set(spu_natives()) - set(ids))
    if missing:
        raise StepError("natives/spu has code for SPU modules this game does not have: " + ", ".join(missing))
    text = "/* written by tools/rebuild.py: the translated SPU modules' image numbers */\n#pragma once\n" + "".join(
        f"#define NATIVE_IMAGE_{n} {i}\n" for n, i in sorted(ids.items(), key=lambda x: x[1]))
    write_if_new(os.path.join(PORT, "native_images.h"), text)


def T(name):
    return os.path.join(ENGINE, "tools", name)


def run(step, cmd, env=None, base=None):
    """One tool, its output in work/logs/<step>.log. A failure stops the build with its error lines and the log's end."""
    os.makedirs(LOGS, exist_ok=True)
    e = dict(base or os.environ)   # base: a whole environment of its own (the compiler's)
    e.update(env or {}, PS3RECOMP=ENGINE, PYTHONUTF8="1")
    lines, told = [], 0
    with open(os.path.join(LOGS, step + ".log"), "ab") as f, \
            subprocess.Popen([str(c) for c in cmd], cwd=PORT, env=e, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as p:
        f.write(("\n$ " + " ".join(map(str, cmd)) + "\n").encode())
        for line in p.stdout:
            f.write(line)
            lines.append(line)
            m = re.match(rb"\s*\[(\d+)/(\d+)\]", line)      # how ninja and build_module.py count: Setup shows it
            if m and int(m[2]) > 10 and time.time() - told >= 1:
                told = time.time()
                print(f"progress: compiling, {int(m[1])} of {int(m[2])}", flush=True)
    out = b"".join(lines).decode("utf-8", "replace")
    if p.returncode:
        errors = [l for l in out.splitlines() if " error: " in l or "error LNK" in l or "undefined symbol" in l][:12]
        raise StepError(f"{next((os.path.basename(str(c)) for c in cmd[1:] if str(c)[0] != chr(45)), cmd[0])} ended with {p.returncode}:\n"
                        + out[-1500:] + "".join("\n" + l for l in errors))
    return out


def patient(fn, *args):
    """A virus scanner or the search index holds a new file for a moment; Windows then says "access denied" or "in use"."""
    for i in range(41):
        try:
            return fn(*args)
        except OSError as e:
            if i == 40 or getattr(e, "winerror", None) not in (5, 32, 145):
                raise
            time.sleep(0.5)


def fresh(*names):
    for n in names:
        p = os.path.join(PORT, n)
        if os.path.isdir(p):
            patient(shutil.rmtree, p)


def write_title_values(_):
    """The title file's numbers for the C code: before every build of the engine, whatever else is skipped (--only). Always those of the
    edition that the sources are written for: the engine is the same for every one, edition.txt beside it says the rest."""
    with open(os.path.join(ROOT, "titles", "BCUS98119.json"), encoding="utf-8") as f:
        t = json.load(f)
    pm = t["policy_module"]
    text = ("/* GENERATED by tools/rebuild.py from titles/%s.json */\n#pragma once\n#define TITLE_ID \"%s\"\n"
            "#define TITLE_EDITION %s\n#define TITLE_PROGRAM %s\n"          # for the log's first lines (port/main.cpp)
            "#define TITLE_PM_EA %su\n#define TITLE_PM_LS %su\n#define TITLE_PM_SIZE %du\n#define TITLE_PM_IMAGE %d\n"
            % (t["title_id"], t["title_id"], json.dumps(t.get("edition", "")), json.dumps(t.get("ppu_hash", "")),
               pm["va"], pm["ls_base"], pm["size"], pm["image"]))
    if "api" in pm:   # what the native job runner needs of this build of the module (engine/libs/spurs/wws_native.h)
        text += ("#define TITLE_PM_JOB_RETURN %su\n#define TITLE_PM_EXECUTOR %su\n#define TITLE_PM_API { %s }\n"
                 "#define TITLE_PM_DEP_KICK_ZERO %d\n#define TITLE_PM_FNV %sull\n"
                 % (pm["job_return"], pm["executor"], ", ".join(a + "u" for a in pm["api"]),
                    1 if pm["dep_kick_zero"] else 0, pm["fnv1a64"]))
    write_if_new(os.path.join(PORT, "title_values.h"), text)                # unchanged: no needless recompile
    import edition as ed
    where = ["0x%08X" % a for a in ed.engine_addresses(ROOT)]
    if "0x%08X" % int(pm["va"], 0) not in where:
        raise StepError("port/stubs.cpp has another address for the job module than the title file (%s)" % pm["va"])
    write_if_new(os.path.join(PORT, "title_addresses.h"), "/* GENERATED by tools/rebuild.py from the EA() of the sources (engine/include/ps3emu/ps3_edition.h) */\n"
                 "#pragma once\nenum { %s, PS3_EA_COUNT };\n#define PS3_EA_LIST(X) %s\n" % (", ".join("ea_" + a for a in where), " ".join("X(%s)" % a for a in where)))


def check_program(t):
    with open(ELF, "rb") as f:
        got = hashlib.sha256(f.read()).hexdigest()
    if got != t["eboot_elf_sha256"]:
        raise StepError(f"eboot/EBOOT.elf is not {t['title_id']} {t['edition']} (sha256 {got})")


def step_inputs(t):
    check_program(t)
    for m, _ in FIRMWARE:
        if not os.path.isfile(os.path.join(FW, m + ".prx")):
            raise StepError(f"firmware/{m}.prx is missing")
    if not os.path.isfile(PY):
        raise StepError(f"no Python environment at {PY}")
    os.makedirs(os.path.join(PORT, "out"), exist_ok=True)
    write_title_values(t)


# The SPU code bodies libsre's SPURS kernel loads into local store besides its two SPU programs (the system service, the
# task manager and the job chain manager): offset in firmware 4.93's module image, size, the rest of the --body spec and
# the SHA-256 of their bytes. Without them that code runs on the SPU interpreter, and a task switch never unwinds the
# host's calls: the first boot of this game stopped on that. Found by content, so another firmware's offsets work too.
LIBSRE_BODIES = (
    (0x21480, 0x2200, "0xA00:0xA00:0x2110", "fbe18b5448c86bda5545b387b55de37022d6992317d785a526f38a5b4c7cf81a"),
    (0x23680, 0x1E40, "0xA00:0xA00:0x1C80", "c514efddd5d2a9a5f4e5c206deda3698c7726fd564762da33f49738ca3592cf2"),
    (0x2A180, 0x3DA0, "0xA00:0xA00:0x3D00", "b4bc8e292ee05064e3edd7111d2aeb20bff4c76bde82a1e148d2efb7d0795539"),
)


def libsre_body_args():
    with open(os.path.join(PORT, "lle", "libsre", "meta", "libsre_image.bin"), "rb") as f:
        img = f.read()
    args = []
    for off, size, rest, sha in LIBSRE_BODIES:
        near = sorted(range(0, len(img) - size + 1, 0x10), key=lambda o: abs(o - off))   # SPU code is 16-byte aligned
        at = next((o for o in near if hashlib.sha256(img[o:o + size]).hexdigest() == sha), None)
        if at is None:
            raise StepError(f"libsre's SPU code body {off:#x} is not in this firmware's libsre (4.93 is the tested one)")
        args += ["--body", f"{at:#x}:{size:#x}:{rest}"]
    return args


def step_firmware(t):
    fresh("lle", "lle_spu")
    for m, base in FIRMWARE:
        run("firmware", [PY, T("lift_firmware_module.py"), os.path.join(FW, m + ".prx"), "--base", base,
                         "--out", os.path.join("lle", m)])
    run("firmware", [PY, T("lift_firmware_spu.py"), "--module-dir", "lle/libsre", "--base", "0x30100000",
                     "--name", "libsre", "--first-image-id", "100"] + libsre_body_args() + ["--out", "lle_spu"])


def uses_so(code_end):
    """Does the game's code set XER[SO] (o-forms, mtxer) or read a CR SO bit (bc, bclr, bcctr, mcrxr, cr logic)?"""
    with open(ELF, "rb") as f:
        code = f.read(code_end - VA_OFFSET)
    o_forms = {8, 10, 40, 104, 136, 138, 200, 202, 232, 233, 234, 235, 266, 457, 459, 489, 491}
    cr_logic = {33, 129, 193, 225, 257, 289, 417, 449}
    for (w,) in struct.iter_unpack(">I", code):
        op, xo = w >> 26, w >> 1 & 0x3FF
        if op == 31 and (xo == 512 or (xo & 0x200 and xo & 0x1FF in o_forms) or (xo == 467 and w >> 11 & 0x3FF == 0x20)):
            return True
        if (op == 16 or (op == 19 and xo in (16, 528))) and not w >> 25 & 1 and w >> 16 & 3 == 3:
            return True
        if op == 19 and xo in cr_logic and 3 in (w >> 21 & 3, w >> 16 & 3, w >> 11 & 3):
            return True
    return False


def step_ppu(t):
    fresh("recompiled")
    run("ppu", [PY, T("ppu_loader.py"), ELF, "-o", "out/"])
    env = fast(FAST, "PORT_LIFT_FAST")
    if env.get("PPU_SO_ZERO", "0") != "0" and uses_so(int(t["code_end"], 0)):
        raise StepError("this executable uses the summary overflow bit: build with PPU_SO_ZERO=0")
    hooks = beside(t, t["hooks"])   # the functions port/title_hooks.cpp may take over
    env["PPU_HOOK_FILE"] = os.environ.get("PPU_HOOK_FILE", hooks)
    jobs = os.environ.get("PORT_LIFT_JOBS") or str(max(1, (os.cpu_count() or 8) - 2))
    out = run("ppu", [PY, T("ppu_lifter.py"), ELF, "--functions", "out/EBOOT.functions.json",
                      "--hle-stubs", "out/EBOOT.imports.json", "--code-end", t["code_end"],
                      "--max-chunk-lines", "150000", "--jobs", jobs, "--output", "recompiled/"], env)
    print("   ", "\n    ".join(out.strip().splitlines()[-3:]))


def step_spu(t):
    # build_spu_workloads.py keeps a lift that is already there, whatever its options were: always start clean
    spu = os.path.join(PORT, "spu")
    fresh(*[os.path.join("spu", n) for n in (os.listdir(spu) if os.path.isdir(spu) else [])
            if n == "images" or n.startswith(("spu_0", "wwsjob_pm_at_"))])
    run("spu", [PY, T("extract_spu_images.py"), ELF, "-o", "spu/images"])
    pm, names = t["policy_module"], t.get("spu_names", {})   # (another edition: the same programs elsewhere keep the names natives/spu knows)
    for n in names:
        if os.path.isfile(os.path.join(spu, "images", n + ".elf")):
            patient(os.replace, os.path.join(spu, "images", n + ".elf"), os.path.join(spu, "images", names[n] + ".elf"))
    name = "wwsjob_pm_at_%08X" % int(pm["va"], 0)
    name = names.get(name, name)
    with open(ELF, "rb") as f:
        f.seek(int(pm["va"], 0) - VA_OFFSET)
        blob = f.read(pm["size"])
    with open(os.path.join(PORT, "out", "wwsjob_pm.bin"), "wb") as f:
        f.write(blob)
    run("spu", [PY, T("wrap_spu_elf.py"), "out/wwsjob_pm.bin", "--base", pm["ls_base"], "--entry", pm["entry"],
                "--out", f"spu/images/{name}.elf"])
    run("spu", [PY, T("build_spu_workloads.py"), "--images", "spu/images", "--lifted", "spu",
                "--out", "spu/spu_workloads.c", "--register-fn", "infamous1_spu_register_all",
                "--constructor", "--title", "infamous1", "--eboot", ELF]
        + [a for n, e in t.get("spu_extra_entries", {}).items() for a in ("--extra-funcs", n + "=" + ",".join(e))],
        lift_spu_env(t))
    with open(os.path.join(PORT, "spu", "spu_workloads.c"), encoding="utf-8") as f:
        if "spu_begin_image(%d); %s_" % (pm["image"], name) not in f.read():
            raise StepError("the policy module's image number is not the title file's (%d)" % pm["image"])


def step_jobs(t):
    fresh(os.path.join("spu", "jobmods"))
    tools = os.path.join(ROOT, "port", "tools")
    run("jobs", [PY, os.path.join(tools, "extract_eboot_jobmods.py"), ELF, "--out", "spu/jobmods"])
    run("jobs", [PY, T("lift_jobmods.py"), "--jobmods", "spu/jobmods", "--out", "spu",
                 "--register", "spu/jobmods_register.c", "--symbol-prefix", "infamous1"]
        + [a for n, e in t.get("spu_job_extra_entries", {}).items() for a in ("--extra-funcs", n + "=" + ",".join(e))],
        lift_spu_env(t))
    run("jobs", [PY, os.path.join(tools, "lift_relocmods.py"), ELF, "--out", "spu"]
        + [a for new, n in t.get("spu_names", {}).items() if n.startswith("relocmod_") for a in ("--name", new + "=" + n)], lift_spu_env(t))


def copy_upscalers():
    """NVIDIA's and AMD's upscalers beside the program, where they are looked for, each with its licence: files of their makers,
    never part of this repository. An SDK that is not there, or a file a running game holds open, is no reason to stop."""
    signed = os.path.join(FFX, "Kits", "FidelityFX", "signedbin")
    for src, name in ((os.path.join(DLSS, "lib", "win", "nvngx_dlss.dll"), "nvngx_dlss.dll"),
                      (os.path.join(DLSS, "LICENSE.txt"), "nvngx_dlss_LICENSE.txt"),
                      (os.path.join(signed, "amd_fidelityfx_loader_vk.dll"), "amd_fidelityfx_loader_vk.dll"),
                      (os.path.join(signed, "amd_fidelityfx_upscaler_vk.dll"), "amd_fidelityfx_upscaler_vk.dll"),
                      (os.path.join(signed, "amd_fidelityfx_framegeneration_vk.dll"), "amd_fidelityfx_framegeneration_vk.dll"),
                      (os.path.join(FFX, "docs", "license.md"), "amd_fidelityfx_LICENSE.md")):
        dst = os.path.join(BUILD, name)
        if not os.path.isfile(src) or (os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src)
                                       and os.path.getmtime(dst) >= os.path.getmtime(src)):
            continue
        try:
            shutil.copy2(src, dst)
        except OSError as e:
            print("    " + name + " not copied: " + str(e))


def settle_times():
    """Ninja and build_module.py go by file times, which an unpacked update gets wrong both ways (tools/source_times.py)."""
    import source_times
    source_times.settle(ROOT, BUILD, ("engine", "port", "natives", "titles"),
                        ["work/port/" + n for n in ("recompiled", "spu", "lle", "lle_spu")], lambda s: print(s, flush=True))


def configure(cmd, env):
    """CMake keeps where it found each tool. When that is gone (another drive, a newer Visual Studio, tools fetched again) it
    stops, today and every day after: then once more without what it kept, and everything is compiled again."""
    from vsenv import cmake_cache_fits, forget_cmake, toolset_fits
    cmake_cache_fits(BUILD)
    toolset_fits(BUILD, env)
    had = os.path.isfile(os.path.join(BUILD, "CMakeCache.txt"))
    try:
        run("engine", cmd, base=env)
    except StepError:
        if not had:
            raise
        print("  the build files of the last time do not work any more: made again", flush=True)
        forget_cmake(BUILD)
        run("engine", cmd, base=env)


NO_MEMORY = ("out of memory", "paging file is too small", "(0x5af)", "bad_alloc", "bad allocation")   # as in build_module.py


def compile_engine(cmd, env):
    """With one compiler per processor a PC with little memory runs out of it: then again with half as many."""
    jobs = int(BUILD_JOBS)
    while True:
        try:
            return run("engine", cmd + ["-j", str(jobs), "--", "-k", "0"], base=env)
        except StepError:
            with open(os.path.join(LOGS, "engine.log"), "rb") as f:
                said = f.read().rsplit(b"\n$ ", 1)[-1].decode("utf-8", "replace").lower()
            if jobs < 2 or not any(m in said for m in NO_MEMORY):
                raise
            jobs = max(1, jobs // 2)
            print(f"  not enough memory: again with {jobs} at a time", flush=True)


def engine_counts():
    """What training runs counted in the engine (tools/counts.py): (flags for the compiler, flags for the linker, the file that is used).
      default                    counts/engine.txt, which comes with the port; without that file, or PORT_COUNTS=0: no counts
      PORT_ENGINE_COUNTS=<file>  another file of that kind (tools/compare_counts.ps1, before one is in the repository)
      PORT_ENGINE_PGO=gen        an engine that counts (tools/train.ps1); PORT_ENGINE_PGO=use:<file>.profdata: counts of this PC's own
      PORT_ENGINE_LTO=1          the compiler looks across the engine's files (ThinLTO). Off until it is measured."""
    import counts
    import port_paths
    llvm = port_paths.get("llvm")
    pgo, cc, link, used = os.environ.get("PORT_ENGINE_PGO", ""), "", "", ""
    names = " -mllvm -static-func-full-module-prefix=false"      # a static function is named by its file, not by the folder too
    if pgo == "gen":
        rt = sorted(glob.glob(os.path.join(llvm, "lib", "clang", "*", "lib", "windows", "clang_rt.profile-x86_64.lib")))
        if not rt:
            raise StepError("PORT_ENGINE_PGO=gen: no clang_rt.profile-x86_64.lib in the LLVM folder")
        cc, link = " /clang:-fprofile-generate -DPORT_PGO_GEN" + names, ' "' + rt[-1].replace("\\", "/") + '"'
    elif pgo and not pgo.startswith("use:"):
        raise StepError(f"PORT_ENGINE_PGO must be gen or use:<file>.profdata, not {pgo!r}")
    elif pgo:
        used = os.path.abspath(pgo[4:])
        if not os.path.isfile(used):
            raise StepError("PORT_ENGINE_PGO: there is no " + used)
    elif os.environ.get("PORT_COUNTS") != "0":
        used = counts.ready(os.environ.get("PORT_ENGINE_COUNTS") or counts.ENGINE, os.path.join(PORT, "counts"), counts.profdata_tool(llvm))
    if used:                                                     # (quoted: the port's folder may have a space in its name)
        cc = (' "/clang:-fprofile-use=' + used.replace("\\", "/") + '" /clang:-Wno-profile-instr-unprofiled'
              " /clang:-Wno-profile-instr-out-of-date" + names)
    if os.environ.get("PORT_ENGINE_LTO") == "1":
        cc, link = cc + " /clang:-flto=thin", link + " /opt:lldltojobs=" + BUILD_JOBS
    return cc, link, used


def step_engine_linux(t):
    """The same with clang, lld and the system's own headers (tools/linux_build.py, docs/LINUX.md)."""
    import linux_build
    if os.environ.get("PORT_ENGINE_PGO") == "gen" or os.environ.get("PORT_ENGINE_LTO") == "1":
        raise StepError("PORT_ENGINE_PGO=gen and PORT_ENGINE_LTO work on Windows only")
    write_title_values(t)
    try:
        found = linux_build.tools()
    except linux_build.Missing as e:
        raise StepError(str(e))
    env = linux_build.environment()
    cc, _, used = engine_counts()
    configure(linux_build.configure_cmd(found, ROOT, os.path.join(ROOT, "engine"), PORT, BUILD, DEPS, PY, cc.replace("/clang:", "")), env)
    said = compile_engine([found["cmake"], "--build", BUILD], env)
    if used:
        import counts
        counts.say_lost(said, "engine")
    library = linux_build.sdl3_library(DEPS)
    if library:
        shutil.copy2(library, os.path.join(BUILD, linux_build.SDL3_FILE))


def step_engine(t):
    if os.path.isfile(os.path.join(READY, "InfamousRecomp.exe")) and os.name == "nt" and os.environ.get("PORT_ENGINE") != "build":
        ready_engine()
    elif os.name == "nt":
        build_engine(t)
    else:
        step_engine_linux(t)
    say_edition(t)


def ready_engine():
    """The finished engine that a release brings along (tools/make_ready.py): nothing is compiled. A file that is the same stays, so that
    a running game or a virus scanner that holds it open is no reason to stop."""
    os.makedirs(BUILD, exist_ok=True)
    for n in sorted(os.listdir(READY)):
        src, dst = os.path.join(READY, n), os.path.join(BUILD, n)
        with open(src, "rb") as f:
            data = f.read()
        if os.path.isfile(dst):
            with open(dst, "rb") as f:
                if f.read() == data:
                    continue
        patient(shutil.copyfile, src, dst)
    print("    the finished engine is in its place", flush=True)


def say_edition(t):
    """edition.txt beside the engine: what this copy of the game has elsewhere. Without it the engine goes by the American disc's."""
    here, there = os.path.join(t["folder"], "edition.txt") if "folder" in t else "", os.path.join(BUILD, "edition.txt")
    if os.path.isfile(here):
        patient(shutil.copyfile, here, there)
    elif os.path.isfile(there):
        patient(os.remove, there)


def build_engine(t):
    write_title_values(t)
    import port_paths
    from vsenv import vs_env, rc_compiler
    from make_ready import engine_from
    made_from = engine_from(ROOT)
    env = vs_env()
    cmake, rc = port_paths.get("cmake"), rc_compiler()
    crt = os.path.isdir(os.path.join(DEPS, "glslang-install-mt"))   # the static C runtime: players need no redistributable
    cc, link, used = engine_counts()
    # A finished engine goes to other PCs: no folder of this one in it, neither in a message nor as the place of its .pdb
    cc += ' "/clang:-ffile-prefix-map=' + ROOT + '=."'
    link += " /PDBALTPATH:InfamousRecomp.pdb"
    gl = os.path.join(DEPS, "glslang-install-mt" if crt else "glslang-install", "lib", "cmake", "glslang")
    configure([cmake, "-S", os.path.join(ROOT, "port"), "-B", BUILD, "-G", "Ninja"]
        + (["-DCMAKE_RC_COMPILER=" + rc] if rc else []) + [
        "-DCMAKE_MAKE_PROGRAM=" + port_paths.get("ninja"), "-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl",
        "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_MSVC_RUNTIME_LIBRARY=" + ("MultiThreaded" if crt else "MultiThreadedDLL"),
        "-DPS3RECOMP_DIR=" + os.path.join(ROOT, "engine"), "-DTITLE_DIR=" + PORT, "-DPython3_EXECUTABLE=" + PY, "-DPS3RECOMP_RSX_VULKAN=ON",
        "-DPS3RECOMP_REQUIRE_GUEST_PROGRAMS=ON",      # without glslang: stop here, not a game with sound and a blank picture
        "-DPS3RECOMP_VULKAN_INCLUDE_DIR=" + os.path.join(DEPS, "Vulkan-Headers", "include"),
        "-DPS3RECOMP_DLSS_SDK=" + DLSS.replace("\\", "/"), "-DPS3RECOMP_FFX_SDK=" + FFX.replace("\\", "/"),
        "-DSDL3_DIR=" + os.path.join(DEPS, SDL3, "cmake"), "-Dglslang_DIR=" + gl,
        "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=/INCREMENTAL:NO /DEBUG /OPT:REF /OPT:ICF" + link,
        "-DCMAKE_C_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG /Z7" + cc, "-DCMAKE_CXX_FLAGS_RELEASE=/O2 /Ob2 /DNDEBUG" + cc], env)
    said = compile_engine([cmake, "--build", BUILD], env)
    if used:
        import counts
        counts.say_lost(said, "engine")
    patient(shutil.copy2, os.path.join(DEPS, SDL3, "lib", "x64", "SDL3.dll"), BUILD)
    copy_upscalers()
    write_if_new(os.path.join(BUILD, "engine-from.txt"), made_from + "\n")      # (tools/make_ready.py: is it made from the files that go out?)


def step_module(t):
    if "untranslated" in t:                                                     # does our own code call something that this program's translation has not?
        with open(os.path.join(PORT, "recompiled", "ppu_recomp.h"), encoding="utf-8") as f:
            absent = t["untranslated"](f.read())
        if absent:
            print("    the translation has no function for %s: the PC functions that call them are off" % ", ".join("%08X" % a for a in sorted(absent)))
            edition(os.path.join(t["folder"], "title.json"), absent)
    write_native_images()
    out = run("module", [PY, "-I", "-X", "utf8", os.path.join(ROOT, "tools", "build_module.py"), "--port", PORT,
                         "--engine", os.path.join(SOURCES, "engine"), "--sources", SOURCES, "--out", os.path.join(BUILD, "module-obj"), "--dll-dir", BUILD, "--jobs", BUILD_JOBS]
              + (["--heat", beside(t, t["heat"])] if "heat" in t else []))
    print("   ", "\n    ".join([l for l in out.splitlines() if l.startswith("[module]")][-3:]))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--title", default="BCUS98119")
    ap.add_argument("--title-file", help="another edition's: the title.json that tools/edition.py wrote (seen from the port's folder)")
    ap.add_argument("--only", choices=STEPS)
    ap.add_argument("--from", dest="start", choices=STEPS, default=STEPS[0])
    a = ap.parse_args()
    if a.title_file:
        try:
            t = edition(a.title_file)
        except StepError as e:
            sys.exit(f"STOPPED: {e}")
    else:
        with open(os.path.join(ROOT, "titles", a.title + ".json"), encoding="utf-8") as f:
            t = json.load(f)
    todo = [a.only] if a.only else list(STEPS[STEPS.index(a.start):])
    fn = {s: globals()["step_" + s] for s in STEPS}
    for s in todo:
        log = os.path.join(LOGS, s + ".log")
        if os.path.isfile(log):
            os.remove(log)

    def timed(s):
        t0 = time.time()
        fn[s](t)
        return s, time.time() - t0

    try:
        # The PPU lift uses every core by itself; the three small lifts share nothing and run side by side after it.
        for s in ("inputs", "ppu"):
            if s in todo:
                print("[%s] %.0f s" % timed(s), flush=True)
        side = [s for s in todo if s in ("firmware", "spu", "jobs")]
        with cf.ThreadPoolExecutor(3) as ex:
            for r in cf.as_completed([ex.submit(timed, s) for s in side]):
                print("[%s] %.0f s" % r.result(), flush=True)
        if "engine" in todo or "module" in todo:
            settle_times()
            if "mirror" in t:       # (a file that an older version left behind is gone only now)
                t["mirror"]()
        for s in ("engine", "module"):   # each uses every core
            if s in todo:
                print("[%s] %.0f s" % timed(s), flush=True)
    except StepError as e:
        sys.exit(f"STOPPED: {e}")
    print("done")


if __name__ == "__main__":
    main()
