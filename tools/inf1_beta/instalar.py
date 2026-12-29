# -*- coding: utf-8 -*-
"""instalar.py - the beta's install, run by "inFamous 1.exe" with the package's own Python (no RPCS3, no Visual Studio).

    python -I -X utf8 instalar.py check   --game <folder|EBOOT.BIN|iso>
    python -I -X utf8 instalar.py install --game <...> [--pup <PS3UPDAT.PUP>] [--copy] [--clean]

Without --pup the PS3 system software comes from Sony's servers. The game's files are only read. Lines for the launcher:
  @STEP <n> <of> <key>     @PCT <0..100>     @INFO <key>=<value>     @ERR <key> <detail>     @DONE
"""
import argparse, hashlib, json, os, re, shutil, subprocess, sys, threading, time

APP = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(APP, "tools"); WORK = os.path.join(APP, "work"); GAME = os.path.join(APP, "game")
FLASH = os.path.join(GAME, "dev_flash"); ELF = os.path.join(APP, "eboot", "EBOOT_inf1.elf")
BUILD = os.path.join(WORK, "port", "build"); BIN = os.path.join(APP, "bin"); PLAY = os.path.join(APP, "play")
READY = os.path.join(APP, "pronto", "Infamous2Game.dll")   # only in the owner's own quick package, never in the public one
PS3TOOL = os.path.join(TOOLS, "ps3tool.py")
ELF_SHA = "095d851432f3b55179cd725b46838ffedb3e5eb9f73889e52b6f11f3d3f494fd"
KNOWN = ("BCES00609", "BCES00220")
PY = [sys.executable, "-I", "-X", "utf8"]
NOWIN = 0x08000000 if os.name == "nt" else 0
_lock = threading.Lock()


def out(s):
    with _lock:
        sys.stdout.write(s + "\n"); sys.stdout.flush()


class Stop(Exception):
    def __init__(self, key, detail=""):
        super().__init__(key + " " + str(detail)); self.key, self.detail = key, str(detail)


def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""): h.update(b)
    return h.hexdigest()


def read_sfo(p):
    b = open(p, "rb").read()
    if b[:4] != b"\0PSF": return {}
    kt, dt, n = (int.from_bytes(b[i:i + 4], "little") for i in (8, 12, 16)); r = {}
    for i in range(n):
        e = b[20 + 16 * i:36 + 16 * i]; ko = int.from_bytes(e[0:2], "little"); fmt = int.from_bytes(e[2:4], "little")
        ln = int.from_bytes(e[4:8], "little"); do = int.from_bytes(e[12:16], "little")
        k = b[kt + ko:b.index(b"\0", kt + ko)].decode("ascii", "replace"); v = b[dt + do:dt + do + ln]
        r[k] = int.from_bytes(v, "little") if fmt == 0x404 else v.rstrip(b"\0").decode("utf-8", "replace")
    return r


def find_disc(p):
    """what the player picked -> the folder that holds PS3_GAME (EBOOT.BIN, USRDIR, PS3_GAME, the disc folder or one above it)"""
    p = os.path.abspath(p)
    if os.path.isfile(p): p = os.path.dirname(p)
    q = p
    for _ in range(4):
        if os.path.isfile(os.path.join(q, "PS3_GAME", "USRDIR", "EBOOT.BIN")): return q
        q = os.path.dirname(q)
    lv = [p]
    for _ in range(3):                                 # up to three folders below it
        nx = []
        for d in lv:
            try: nx += [e.path for e in os.scandir(d) if e.is_dir() and not e.is_symlink()]
            except OSError: pass
        lv = sorted(nx)[:400]
        for d in lv:
            if os.path.isfile(os.path.join(d, "PS3_GAME", "USRDIR", "EBOOT.BIN")): return d
    return None


def run(cmd, env=None, on_line=None, log=None):
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env, cwd=APP, creationflags=NOWIN,
                         text=True, encoding="utf-8", errors="replace")
    last = []
    for ln in p.stdout:
        ln = ln.rstrip()
        if log: log.write(ln + "\n"); log.flush()
        if ln: last = (last + [ln])[-12:]
        if on_line: on_line(ln)
    return p.wait(), last


def check(path):
    if not os.path.exists(path): raise Stop("not_found", path)
    if path.lower().endswith(".iso"):
        out("@INFO kind=iso"); return None
    d = find_disc(path)
    if not d: raise Stop("no_game", path)
    sfo = read_sfo(os.path.join(d, "PS3_GAME", "PARAM.SFO")) if os.path.isfile(os.path.join(d, "PS3_GAME", "PARAM.SFO")) else {}
    out("@INFO kind=folder"); out("@INFO disc=" + d); out("@INFO id=" + str(sfo.get("TITLE_ID", "?"))); out("@INFO title=" + re.sub(r"\s+", " ", str(sfo.get("TITLE", "?"))))
    tmp = os.path.join(WORK, "check.elf"); os.makedirs(WORK, exist_ok=True)
    rc, last = run(PY + [PS3TOOL, "decrypt", os.path.join(d, "PS3_GAME", "USRDIR", "EBOOT.BIN"), tmp])
    if rc or not os.path.isfile(tmp): raise Stop("decrypt", last[-1] if last else rc)
    ok = sha256(tmp) == ELF_SHA
    if not ok:
        os.remove(tmp); raise Stop("other_version", sfo.get("TITLE_ID", "?"))
    os.makedirs(os.path.dirname(ELF), exist_ok=True); os.replace(tmp, ELF)
    out("@INFO code=ok")
    return d


def copy_tree(src, dst, lo, hi):
    files = [(os.path.join(r, f), os.path.getsize(os.path.join(r, f))) for r, _, fs in os.walk(src) for f in fs]
    total = sum(s for _, s in files) or 1; done = 0; t = 0
    if shutil.disk_usage(APP).free < total + (6 << 30): raise Stop("disk", "%.1f GB" % ((total + (6 << 30)) / (1 << 30)))
    for f, s in files:
        d = os.path.join(dst, os.path.relpath(f, src)); os.makedirs(os.path.dirname(d), exist_ok=True)
        if not (os.path.isfile(d) and os.path.getsize(d) == s): shutil.copyfile(f, d)
        done += s
        if time.time() - t > 0.3: t = time.time(); out("@PCT %.1f" % (lo + (hi - lo) * done / total))


def cpu_jobs():
    n = os.cpu_count() or 4; gb = 8.0
    try:
        import ctypes
        class M(ctypes.Structure):
            _fields_ = [("l", ctypes.c_uint32), ("load", ctypes.c_uint32)] + [(k, ctypes.c_uint64) for k in ("tp", "ap", "tpf", "apf", "tv", "av", "ae")]
        m = M(); m.l = ctypes.sizeof(M); ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)); gb = m.ap / (1 << 30)
    except Exception: pass
    return max(1, min(n, int(gb / 1.1)))


def firmware(pup, log):
    ext = os.path.join(FLASH, "sys", "external"); need = ("liblv2.sprx", "libsysmodule.sprx", "libsre.sprx")
    if not pup and all(os.path.isfile(os.path.join(ext, m)) for m in need) and os.path.isdir(os.path.join(FLASH, "data", "font")): return
    if not pup:
        sys.path.insert(0, TOOLS); import sony_files as S
        dl = os.path.join(WORK, "download"); os.makedirs(dl, exist_ok=True); pup = os.path.join(dl, "PS3UPDAT.PUP"); done = False
        class P:                                   # sony_files' progress object
            def __init__(s): s.n = 0
            def say(s, *a, **k): pass
            def add(s, n, what=""):
                s.n += n; out("@PCT %.1f" % (1 + 6 * min(1, s.n / S.FW_SIZE)))
        if os.path.isfile(pup) and S.file_hash(pup, "sha256") == S.FW_SHA256: done = True
        err = ""
        for url in () if done else S.FW_URLS:
            try:
                S.download(url, pup, S.FW_SIZE, "4.93", P(), lambda p: None if S.file_hash(p, "sha256") == S.FW_SHA256 else "wrong SHA-256"); done = True; break
            except BaseException as e: err = str(e)
        if not done: raise Stop("download", err)
    tmp = os.path.join(WORK, "flash_tmp"); shutil.rmtree(tmp, ignore_errors=True)
    rc, last = run(PY + [PS3TOOL, "pup", pup, tmp], log=log)
    if rc: raise Stop("firmware", last[-1] if last else rc)
    if not all(os.path.isfile(os.path.join(tmp, "sys", "external", m)) for m in need): raise Stop("firmware", "sys/external")
    shutil.rmtree(FLASH, ignore_errors=True); os.makedirs(GAME, exist_ok=True); shutil.move(tmp, FLASH)


# share of the whole bar per build step (measured on a 6-core PC)
SPAN = {"inputs": (12, 12.5), "port": (12.5, 13), "firmware": (13, 14), "ppu": (14, 44), "spu": (44, 48), "jobs": (48, 54), "module": (54, 98)}


def build(log):
    e = {k: v for k, v in os.environ.items() if not k.upper().startswith(("PORT_", "PS3_", "PPU_", "SPU_"))}
    jobs = cpu_jobs()
    e.update(PYTHONUTF8="1", PORT_LLVM=os.path.join(APP, "llvm"), PORT_ENGINE_EXE=os.path.join(BIN, "Infamous2Recomp.exe"), PORT_JOBS=str(jobs),
             PORT_LIFT_JOBS=str(jobs), PORT_PGO="use:" + os.path.join(APP, "profile", "inf1.profdata"), PORT_SETUP_NO_RPCS3="1",
             PORT_LIFT_OPT="/clang:-O2;/arch:AVX2;/GS-;/clang:-mtune=znver1;/clang:-flto=thin")
    out("@INFO jobs=%d" % jobs)
    state = {"s": "inputs", "t": time.time(), "run": True, "m": 0}; est = {"inputs": 5, "port": 2, "firmware": 40, "ppu": 480, "spu": 60, "jobs": 150, "module": 700}
    clog = os.path.join(BUILD, "module-obj", "compile.log")
    def tick():
        while state["run"]:
            s = state["s"]; lo, hi = SPAN[s]; dt = time.time() - state["t"]; f = 1 - 2.0 ** (-dt / (est[s] * 0.55))
            if s == "module":
                try:
                    n = open(clog, encoding="utf-8", errors="replace").read().count("exit 0)"); f = 0.6 * min(1, n / 104) + (0.39 * (1 - 2.0 ** (-(dt - state["m"]) / 200)) if n >= 104 else 0); state["m"] = dt if n < 104 else state["m"]
                except OSError: f = 0
            out("@PCT %.1f" % (lo + (hi - lo) * min(f, .995))); time.sleep(1.5)
    threading.Thread(target=tick, daemon=True).start()
    def line(ln):
        m = re.match(r"\[(\w+)\]$", ln)
        if m and m[1] in SPAN: state["s"], state["t"] = m[1], time.time(); out("@INFO build=" + m[1])
    try:
        for attempt in (1, 2, 3):                      # the compiler itself crashed now and then on the test PC and passed when run again
            only = "inputs,port,firmware,ppu,spu,jobs,module" if attempt == 1 else "module"
            if attempt == 3: e["PORT_JOBS"] = str(max(1, jobs // 2)); e["PORT_MODULE_LINK"] = "/opt:lldltojobs=2"
            rc, last = run(PY + [os.path.join(TOOLS, "rebuild_inf1.py"), "--only", only], env=e, on_line=line, log=log)
            if rc == 0: break
            if state["s"] != "module": break
            log.write("---- attempt %d failed ----\n" % attempt)
    finally: state["run"] = False
    dll = os.path.join(BUILD, "Infamous2Game.dll")
    if rc or not os.path.isfile(dll): raise Stop("build", " / ".join(last[-3:]))
    put(dll)


def put(dll):
    os.makedirs(PLAY, exist_ok=True)
    for n in os.listdir(BIN):
        s = os.path.join(BIN, n)
        if os.path.isfile(s): shutil.copy2(s, PLAY)
    tmp = os.path.join(PLAY, "Infamous2Game.dll.new"); shutil.copyfile(dll, tmp); os.replace(tmp, os.path.join(PLAY, "Infamous2Game.dll"))


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("mode", choices=("check", "install")); ap.add_argument("--game", required=True); ap.add_argument("--pup", default="")
    ap.add_argument("--copy", action="store_true"); ap.add_argument("--clean", action="store_true"); a = ap.parse_args()
    if a.mode == "check": check(a.game); out("@DONE"); return
    os.makedirs(os.path.join(WORK, "logs"), exist_ok=True); t0 = time.time()
    with open(os.path.join(WORK, "logs", "install.log"), "a", encoding="utf-8") as log:
        log.write("==== install %s\n" % time.strftime("%Y-%m-%d %H:%M:%S"))
        gb = 3 if os.path.isfile(READY) else 6
        if shutil.disk_usage(APP).free < gb << 30: raise Stop("disk", "%d GB" % gb)
        out("@STEP 1 5 check"); src = a.game
        if src.lower().endswith(".iso"):
            if not os.path.isfile(src): raise Stop("not_found", src)
            dst = os.path.join(GAME, "disc"); rc, last = run(PY + [PS3TOOL, "iso", src, dst], log=log)
            if rc: raise Stop("iso", last[-1] if last else rc)
            src = dst
        disc = check(src)
        out("@STEP 2 5 firmware"); out("@PCT 1"); firmware(a.pup, log); out("@PCT 8")
        out("@STEP 3 5 files")
        if a.copy and not os.path.abspath(disc).startswith(GAME):
            d = os.path.join(GAME, "disc"); copy_tree(os.path.join(disc, "PS3_GAME"), os.path.join(d, "PS3_GAME"), 8, 12); disc = d
        if os.path.isfile(READY): put(READY)
        else: out("@STEP 4 5 build"); build(log)
        out("@STEP 5 5 finish")
        json.dump({"disc": disc, "id": read_sfo(os.path.join(disc, "PS3_GAME", "PARAM.SFO")).get("TITLE_ID", "?"), "dll": sha256(os.path.join(PLAY, "Infamous2Game.dll")),
                   "seconds": round(time.time() - t0)}, open(os.path.join(APP, "install.json"), "w", encoding="utf-8"), ensure_ascii=False, indent=1)
        if a.clean:                                    # only what this install made: the translated sources, the objects, the download
            for d in (os.path.join(WORK, "port"), os.path.join(WORK, "download"), os.path.join(WORK, "flash_tmp")): shutil.rmtree(d, ignore_errors=True)
        out("@INFO seconds=%d" % (time.time() - t0)); out("@PCT 100"); out("@DONE")


if __name__ == "__main__":
    for s in (sys.stdout, sys.stderr): s.reconfigure(encoding="utf-8", errors="replace")
    try: main()
    except Stop as e: out("@ERR %s %s" % (e.key, e.detail.replace("\n", " "))); sys.exit(1)
    except Exception as e:
        import traceback
        os.makedirs(os.path.join(WORK, "logs"), exist_ok=True); open(os.path.join(WORK, "logs", "install.log"), "a", encoding="utf-8").write(traceback.format_exc())
        out("@ERR unexpected %s: %s" % (type(e).__name__, str(e).replace("\n", " "))); sys.exit(1)
