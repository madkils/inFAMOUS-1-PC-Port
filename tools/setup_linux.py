"""Setup on Linux: what tools/setup.ps1 does on Windows, in the same five steps. tools/setup.sh starts it and names its options.

  1. this PC, the game (which copy is it, whole and decrypted? tools/game_copy.py), the free space
  2. the game's files into game/ (5.7 GB, copied or unpacked, never moved), or a link to them
  3. the game's program (tools/game_copy.py) and three modules of the PS3's system software, decrypted (tools/sony_files.py)
  4. the build tools and libraries, downloaded with known hashes (tools/fetch_linux.py), nothing is installed
  5. the game translated and compiled on this PC (tools/rebuild.py), then its shaders made for this PC's graphics card

It can be closed at any time: the next start goes on where it stopped. The game, the key of its disc and its license are the player's own. What an
RPCS3 has is used when there is one; none is needed.
"""
import argparse
import glob
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import game_copy   # noqa: E402
import start_linux   # noqa: E402

TITLE = os.path.join(ROOT, "titles", "BCUS98119.json")
EDITION = os.path.join(ROOT, "work", "edition", "title.json")       # another edition's, for the build (tools/edition.py)
COPY = os.path.join(ROOT, "work", "edition", "copy.json")           # and what belongs to the player's copy of it (tools/game_copy.py)
STATE, LOGS, BUILD = (os.path.join(ROOT, "work", *n) for n in (("setup.json",), ("logs",), ("port", "build")))
DISC, HDD, ELF, FIRMWARE = (os.path.join(ROOT, *n) for n in (("game", "disc"), ("game", "dev_hdd0", "game"), ("eboot", "EBOOT.elf"), ("firmware",)))
STEPS = {"inputs": "checking", "ppu": "translating the game's program", "firmware": "translating the system modules",
         "spu": "translating the SPU programs", "jobs": "translating the SPU jobs", "engine": "compiling the engine", "module": "compiling the game"}
GLIBC = (2, 35)
GB = 1 << 30


class Stop(Exception):
    """What went wrong, in words for the player. code: what it is, for RecompLauncher (recomplauncher.json, "exit_codes")"""
    def __init__(self, text, code=0):
        super().__init__(text)
        self.code = code


log = None
wide = 0        # how long the progress line on the screen is
tell = None     # tools/recomplauncher.py: (text, passing) gets every line instead of the terminal
stopped = None  # the Stop that main() ended with


def note(text):
    if log:
        log.write(text + "\n")
        log.flush()


def say(text=""):
    global wide
    if tell:
        note(text)
        return tell(text, False)
    if wide:
        print("\r" + " " * wide + "\r", end="")
        wide = 0
    print(text, flush=True)
    note(text)


def progress(text):
    """One line that writes over itself; nothing when nobody looks at a terminal"""
    global wide
    if tell:
        tell(text, True)
    elif sys.stdout.isatty():
        text = "  " + text[:max(20, shutil.get_terminal_size().columns - 4)]
        print("\r" + text + " " * (wide - len(text)), end="", flush=True)
        wide = len(text)


def run(args, doing="", env=None, quiet=False):
    """One of the port's programs, its lines on the screen and in the log. A failure is a Stop with the last line it said.
    -> what a line of JSON says (tools/game_copy.py); with "why" in it that is a Stop, too"""
    note("> " + " ".join(args))
    p = subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace",
                         env=dict(os.environ, PYTHONUNBUFFERED="1", **(env or {})), cwd=ROOT)
    import threading
    t0, last, busy, answer = time.time(), "", [doing], {}

    def minutes():
        while busy:
            if doing and time.time() - heard[0] > 1:
                progress(f"{doing} ({int((time.time() - t0) // 60)} min)")
            time.sleep(1)
    heard = [0.0]
    if doing and (tell or sys.stdout.isatty()):
        threading.Thread(target=minutes, daemon=True).start()
    try:
        for line in p.stdout:
            line = line.rstrip()
            if not line:
                continue
            m = re.match(r"\s*progress:\s*(.*)|SHADERS (\d+) (\d+)$", line)
            if m:
                heard[0] = time.time()
                progress(m[1] if m[1] is not None else f"{doing}: {m[2]} of {m[3]}")
                continue
            if m := re.match(r"\s*log: (.*)", line):                        # for the log alone
                note(m[1])
                continue
            if line.startswith("{"):
                note(line)
                answer = json.loads(line)
                continue
            last = line.strip()
            note(line) if quiet else say(line)
        code = p.wait()
    except KeyboardInterrupt:
        p.wait()
        raise
    finally:
        busy.clear()
        if p.poll() is None:
            p.kill()
        p.stdout.close()
    if code:
        raise Stop(last or f"{os.path.basename(args[-1])} ended with {code}")
    if answer.get("why"):
        raise Stop(answer["why"], answer["code"])
    return answer


def tool(name, *args, **k):
    return run([sys.executable, "-I", os.path.join(HERE, name), *args], **k)


def sha256(path):
    try:
        with open(path, "rb") as f:
            return hashlib.file_digest(f, "sha256").hexdigest()
    except OSError:
        return ""


# ---------------------------------------------------------------- questions

def asker():
    """A program that can show a window for a question, when there is a desktop and no terminal"""
    if sys.stdin.isatty() or not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        return ""
    return next((n for n in ("zenity", "kdialog") if shutil.which(n)), "")


def yes_no(text, default=True):
    if sys.stdin.isatty():
        while True:
            a = input(f"  {text} [{'Y/n' if default else 'y/N'}] ").strip().lower()
            if a in ("", "y", "yes", "n", "no"):
                return default if not a else a[0] == "y"
    w = asker()
    if not w:
        return default
    return subprocess.run([w, "--question", "--title=inFAMOUS", "--width=500", "--text=" + text] if w == "zenity" else [w, "--title", "inFAMOUS", "--yesno", text]).returncode == 0


def ask_path(text):
    if sys.stdin.isatty():
        a = input(f"  {text}\n  (drag it into this window, or type where it is): ").strip()
        if len(a) > 1 and a[0] == a[-1] and a[0] in "'\"":
            a = a[1:-1]
        return os.path.expanduser(a.replace("\\ ", " "))
    w = asker()
    if not w:
        return ""
    r = subprocess.run([w, "--file-selection", "--directory", "--title=" + text] if w == "zenity" else [w, "--title", text, "--getexistingdirectory", os.path.expanduser("~")],
                       stdout=subprocess.PIPE, text=True)
    return r.stdout.strip()


# ---------------------------------------------------------------- the player's game

def rpcs3_folders():
    home, conf = os.path.expanduser("~"), os.environ.get("XDG_CONFIG_HOME") or os.path.expanduser("~/.config")
    return [d for d in (os.path.join(conf, "rpcs3"), os.path.join(home, ".var/app/net.rpcs3.RPCS3/config/rpcs3")) if os.path.isdir(d)]


def hdds():
    return [h for d in rpcs3_folders() if os.path.isdir(h := os.path.join(d, "dev_hdd0"))]


def look(path, rap=""):
    try:
        return game_copy.look(path, rap, hdds())
    except game_copy.No as e:
        raise Stop(str(e), e.code)


def select_game(a, state):
    """-> what tools/game_copy.py says of the copy that was chosen"""
    if a.game:
        return look(os.path.expanduser(a.game), a.disc_key)
    if state["game"] and os.path.exists(state["game"]):
        say(f"  going on with the game in {state['game']}")
        return look(state["game"], a.disc_key or state["key"])
    # RPCS3's, and the folders that EmuDeck makes, also on an SD card
    more = [p for d in (os.path.expanduser("~/Emulation"), "/run/media/*/Emulation", "/run/media/*/*/Emulation") for p in sorted(glob.glob(d + "/roms/ps3/*"))]
    for about in game_copy.find(rpcs3_folders(), hdds(), more):
        say(f"  found on this PC: {about['path']}")         # (tools/install_gui.sh reads this line)
        say(f"    {about['name']}")
        if a.yes or yes_no("Use this copy of the game? " + about["path"]):
            return about
    p = "" if a.yes else ask_path("Your copy of inFAMOUS for the PS3: the folder that holds PS3_GAME, a disc image (.iso), or the folder or .pkg from the PlayStation Store")
    if not p:
        raise Stop("No game was chosen.\nNeeded is your own copy of inFAMOUS for the PS3, from any region: its folder, decrypted, a disc image, or a copy from the PlayStation Store.\n"
                   "Start Setup again and choose it, or: ./setup.sh --game <folder, .iso or .pkg>", 71)
    return look(p, a.disc_key)


def game_files(about):
    """What of a copy in a folder is copied, as {name in game/disc: file}: PS3_GAME and the disc's mark, PARAM.SFO last (it says that all is there)"""
    folder = about["path"]
    if about["kind"] == "store":            # (its folder has the title ID for a name, and is what a disc has as PS3_GAME)
        names = [os.path.relpath(os.path.join(top, f), folder) for top, _, fs in os.walk(folder) for f in fs if not os.path.islink(os.path.join(top, f))]
        return {os.path.join("PS3_GAME", n): os.path.join(folder, n) for n in sorted(names, key=lambda n: (n == "PARAM.SFO", n))}
    out = [os.path.relpath(os.path.join(top, f), folder) for top, _, fs in os.walk(os.path.join(folder, "PS3_GAME")) for f in fs if not os.path.islink(os.path.join(top, f))]
    out += ["PS3_DISC.SFB"] if os.path.isfile(os.path.join(folder, "PS3_DISC.SFB")) else []
    return {n: os.path.join(folder, n) for n in sorted(out, key=lambda n: (n == os.path.join("PS3_GAME", "PARAM.SFO"), n))}


def copied(source, to):
    try:
        s, t = os.stat(source), os.stat(to)
    except OSError:
        return False
    return s.st_size == t.st_size and abs(s.st_mtime - t.st_mtime) <= 2        # (a FAT drive keeps times to 2 seconds)


def copy(files, to, what):
    """files: {name in to: file}. A file gets its name when it is whole, so a copy that was broken off goes on where it stopped"""
    left = [n for n in files if not copied(files[n], os.path.join(to, n))]
    total, done = sum(os.path.getsize(files[n]) for n in left), 0
    if left:
        say(f"  copying {what}: {total / GB:.1f} GB")
    for n in left:
        s, t = files[n], os.path.join(to, n)
        os.makedirs(os.path.dirname(t), exist_ok=True)
        with open(s, "rb") as i, open(t + ".part", "wb") as o:
            while b := i.read(4 << 20):
                o.write(b)
                done += len(b)
                progress(f"{100 * done // max(1, total)} % ({done / GB:.1f} of {total / GB:.1f} GB)")
        os.utime(t + ".part", ns=(os.stat(s).st_atime_ns, os.stat(s).st_mtime_ns))
        os.replace(t + ".part", t)


# ---------------------------------------------------------------- this PC

def has_vulkan():
    dirs = (os.environ.get("XDG_DATA_DIRS") or "/usr/local/share:/usr/share").split(":") + ["/usr/share", "/usr/local/share", "/etc", "/run/opengl-driver/share"]
    if not any(glob.glob(os.path.join(d, "vulkan", "icd.d", "*.json")) for d in dirs if d):
        return False
    import ctypes
    try:
        ctypes.CDLL("libvulkan.so.1")
        return True
    except OSError:
        return any(os.path.exists(os.path.join(d, "libvulkan.so.1")) for d in ("/usr/lib/x86_64-linux-gnu", "/usr/lib64", "/usr/lib", "/run/opengl-driver/lib"))


def look_at_pc():
    v = tuple(int(n) for n in re.findall(r"\d+", os.confstr("CS_GNU_LIBC_VERSION") or "")[:2])
    if v < GLIBC:
        raise Stop(f"This Linux is too old for the port: its C library is {'.'.join(map(str, v)) or 'not glibc'}, needed is {'.'.join(map(str, GLIBC))} (a distribution from 2022 or later).", 77)
    if not has_vulkan():
        raise Stop("This PC has no Vulkan driver. The game needs one: Mesa's (often named mesa-vulkan-drivers or vulkan-radeon / vulkan-intel) or NVIDIA's own,\n"
                   "and the loader libvulkan.so.1. Desktops have them already.", 77)
    try:                                    # a drive of Windows or an SD card in FAT has no links, and the build needs them
        with tempfile.TemporaryDirectory(dir=os.path.join(ROOT, "tools-cache")) as d:
            os.symlink("x", os.path.join(d, "link"))
    except OSError:
        raise Stop(f"The drive with this folder has no links, as Linux needs them: {ROOT}\nMove the port to a drive with a file system of Linux, for example your home folder.", 78)


def space_needed(copy_bytes, missing_modules):
    out = [("the game's files", copy_bytes)]
    if missing_modules:
        out.append(("the PS3's system software (deleted again)", GB // 2))
    if not os.path.isfile(os.path.join(ROOT, "tools-cache", "llvm", ".ready")):
        out.append(("the build tools", int(3.5 * GB)))
    if not os.path.isfile(os.path.join(BUILD, "InfamousRecomp")):
        out.append(("building the game", 2 * GB))
    return [(w, n) for w, n in out if n]


def jobs(a):
    """Every core but one, and 1.5 GB of memory for each"""
    if a.jobs:
        return a.jobs
    if os.environ.get("PORT_JOBS", "").isdigit():
        return int(os.environ["PORT_JOBS"])
    memory = os.sysconf("SC_PAGE_SIZE") * os.sysconf("SC_PHYS_PAGES") / GB
    return max(1, min(len(os.sched_getaffinity(0)) - 1, int(memory / 1.5)))


# ---------------------------------------------------------------- what is done already

def read_state():
    s = dict(game="", key="", copying="", link=False, stamp="", built=[], sources="")
    try:
        with open(STATE, encoding="utf-8") as f:
            s.update({k: v for k, v in json.load(f).items() if k in s})
    except (OSError, ValueError):
        pass
    return s


def save_state(s):
    os.makedirs(os.path.dirname(STATE), exist_ok=True)
    with open(STATE + ".part", "w", encoding="utf-8") as f:
        json.dump(s, f, indent=1)
    os.replace(STATE + ".part", STATE)


def stamp(*what, of=sha256):
    """One hash over files: (folder, pattern), ** = with everything below. of: what counts of a file"""
    h = hashlib.sha256()
    for d, pattern in what:
        for f in sorted(glob.glob(os.path.join(glob.escape(os.path.join(ROOT, d)), pattern), recursive=True)):
            if os.path.isfile(f) and "__pycache__" not in f:
                h.update(f"{os.path.relpath(f, ROOT)} {of(f)}\n".encode())
    return h.hexdigest()


def size_and_time(path):
    s = os.stat(path)
    return f"{s.st_size} {int(s.st_mtime)}"


def translation_stamp():
    """What the translation is made from: another version of the port, or of the game's program, translates anew (each edition's is another)"""
    return stamp(("engine/tools", "*.py"), ("port/tools", "*.py"), ("titles", "*.json"), ("titles", "*.hooks.txt"), ("titles", "*branches.txt"), ("natives/spu", "*.c"),
                 ("firmware", "*.prx"), ("eboot", "EBOOT.elf"), ("tools", "rebuild.py"), *([("work/edition", "title.json"), ("work/edition", "hooks.txt")] if os.path.isfile(EDITION) else []))


def sources_stamp(of=size_and_time):
    """What the game is compiled from: an update of the port changes it. Looked at before every start, so only sizes and times"""
    return stamp(*((d, "**") for d in ("engine/libs", "engine/runtime", "engine/include", "engine/tools", "natives", "port", "titles", "counts")), ("engine", "CMakeLists.txt"),
                 ("tools", "*build*.py"), of=of)


def is_built():
    return all(os.path.isfile(os.path.join(BUILD, n)) for n in ("InfamousRecomp", "libSDL3.so.0")) and \
        any(os.path.isfile(os.path.join(BUILD, n)) for n in ("libInfamousGame.so", "libInfamousGame_v2.so")) and read_state()["sources"] == sources_stamp()


# ---------------------------------------------------------------- the five steps

def is_elf(path):
    try:
        with open(path, "rb") as f:
            return f.read(4) == b"\x7fELF"
    except OSError:
        return False


def decrypt(source, to):
    os.makedirs(os.path.dirname(to), exist_ok=True)
    if is_elf(source):
        shutil.copyfile(source, to + ".new")
    else:
        tool("sony_files.py", "decrypt", source, to + ".new", doing="decrypting " + os.path.basename(source))
    os.replace(to + ".new", to)


def is_open(title_id):
    """The program of this copy was decrypted before: its license is not needed again"""
    try:
        with open(COPY, encoding="utf-8") as f:
            return json.load(f)["title_id"] == title_id and os.path.isfile(ELF)
    except (OSError, ValueError, KeyError):
        return False


def program(game, title, state, near):
    """The program of the copy in this folder (what a disc has as PS3_GAME), decrypted, when the port works with it"""
    right = title["eboot_elf_sha256"]
    if game_copy.sfo(game).get("TITLE_ID") == title["title_id"]:        # perhaps the program the port was written with: its hash says it
        if sha256(ELF) != right:
            usr = os.path.join(game, "USRDIR")
            source = next((p for n in ("EBOOT.elf", "EBOOT.BIN") if sha256(p := os.path.join(usr, n)) == right), os.path.join(usr, "EBOOT.BIN"))
            tool("fetch_linux.py", "--pycrypto")
            decrypt(source, ELF + ".us")
            if sha256(ELF + ".us") == right:
                os.replace(ELF + ".us", ELF)
            else:                                                       # (another version of it, or a changed one)
                os.remove(ELF + ".us")
        if sha256(ELF) == right:
            for f in (EDITION, COPY):
                if os.path.exists(f):
                    os.remove(f)
            return
    tool("fetch_linux.py", "--pycrypto")
    tool("game_copy.py", "program", game, "--beside", near, *(["--rap", state["key"]] if state["key"].lower().endswith(".rap") else []),
         *(n for h in hdds() for n in ("--hdd", h)), doing="looking at the game's program")


def firmware_modules(modules):
    """The three modules of the system software"""

    def missing():
        return [m for m in modules if sha256(os.path.join(FIRMWARE, m + ".prx")) != modules[m]]
    if missing():
        tool("fetch_linux.py", "--pycrypto")
    for m in missing():                     # an RPCS3's, when it is the right version
        for d in rpcs3_folders():
            s, t = os.path.join(d, "dev_flash", "sys", "external", m + ".sprx"), os.path.join(FIRMWARE, m + ".prx.rpcs3")
            if os.path.isfile(s):
                try:
                    decrypt(s, t)
                    if sha256(t) == modules[m]:
                        os.replace(t, os.path.join(FIRMWARE, m + ".prx"))
                        break
                except (Stop, OSError) as e:
                    note(f"{m} from RPCS3: {e}")
                if os.path.exists(t):
                    os.remove(t)
    if missing():
        tool("sony_files.py", "firmware", FIRMWARE, doing="the PS3's system software")
    for m in modules:
        say(f"  {m}: right")


def compile_game(a, title, state):
    """Step 5"""
    which = ["--title-file", EDITION] if os.path.isfile(EDITION) else ["--title", title["title_id"]]
    now = translation_stamp()
    if state["stamp"] != now:
        state.update(stamp=now, built=[])
    env, sizes = dict(PORT_JOBS=str(jobs(a))), sources_stamp(os.path.getsize)
    for s, words in STEPS.items():
        if s in state["built"]:
            say(f"  {words}: done before")
            continue
        t0 = time.time()
        for again in (False, True):
            try:
                tool("rebuild.py", *which, "--only", s, doing=words, env=env, quiet=True)
                break
            except Stop as e:
                if again or s not in ("engine", "module"):          # (these two go on where they stopped)
                    raise Stop(f"This step did not work: {words}\n{e}\nMore about it: {os.path.join(LOGS, s + '.log')}\nStart Setup again to go on from this step.")
                say(f"  {words} stopped, once more")
        say(f"  {words}: done ({math.ceil((time.time() - t0) / 60)} min)")
        if s in ("ppu", "firmware", "spu", "jobs"):
            state["built"].append(s)
            save_state(state)
    # taken now: the build sets the files' times (tools/source_times.py). Not kept when an update was unpacked in the middle of it
    state["sources"] = sources_stamp() if sources_stamp(os.path.getsize) == sizes else ""
    if not is_there():
        raise Stop(f"The game was built, but a part of it is not in {BUILD}")


def is_there():
    return all(os.path.isfile(os.path.join(BUILD, n)) for n in ("InfamousRecomp", "libSDL3.so.0"))


def menu_entry(data):
    """The game in the desktop's menu. Only for this user, and only this one file."""
    d = os.path.join(os.path.dirname(data), "applications")
    os.makedirs(d, exist_ok=True)
    play = os.path.join(HERE, "play.sh")
    # (the rules of these files: quotes, and a backslash before what a shell reads; % is doubled)
    exe = re.sub(r'(["`$\\])', r"\\\1", play).replace("\\", "\\\\").replace("%", "%%")
    icon = os.path.join(DISC, "PS3_GAME", "ICON0.PNG")
    with open(os.path.join(d, "infamous-port.desktop"), "w", encoding="utf-8", newline="\n") as f:
        f.write("[Desktop Entry]\nType=Application\nName=inFAMOUS (PC port)\nComment=Your own copy of the game\n"
                f'Exec="{exe}"\n' + (f"Icon={icon}\n" if os.path.isfile(icon) else "") + "Categories=Game;\nTerminal=false\n")


def follow_move(data):
    """The port's folder was moved or renamed: the entry in the menu goes with it. One that still starts something, or none, stays as it is"""
    try:
        with open(os.path.join(os.path.dirname(data), "applications", "infamous-port.desktop"), encoding="utf-8") as f:
            exe = re.search(r'^Exec="(.*)"$', f.read(), re.M)
        if exe and not os.path.exists(re.sub(r"\\(.)", r"\1", exe[1].replace("%%", "%").replace("\\\\", "\\"))):
            menu_entry(data)
    except (OSError, ValueError):
        pass


def setup(a):
    with open(TITLE, encoding="utf-8") as f:
        title = json.load(f)
    with open(os.path.join(HERE, "firmware.json"), encoding="utf-8") as f:
        firmware = json.load(f)
    state, step = read_state(), lambda n, text: say(f"\n[{n}/5] {text}")

    step(1, "Looking at this PC and your game")
    look_at_pc()
    linked = os.path.islink(DISC)
    if linked and a.copy_game and not a.game:
        a.game = os.path.realpath(DISC)
    own, rap = None, next((k for k in (a.disc_key, state["key"]) if k.lower().endswith(".rap") and os.path.isfile(k)), "")
    if not a.game and game_copy.sfo(os.path.join(DISC, "PS3_GAME")):
        try:
            own = look(DISC, rap)
        except Stop as e:
            note(f"the copy in {DISC}: {e}")
    about = own or select_game(a, state)
    source = DISC if own else about["path"]
    if not own and os.path.realpath(source) == os.path.realpath(DISC) and not linked:
        own = about
    image, package, in_folder = about["kind"] == "image", about["kind"] == "package", about["kind"] in ("disc", "store")
    if a.link_game and not own and about["kind"] != "disc":
        raise Stop("--link-game is for a copy of the disc in a folder. " + ("A disc image is unpacked into the port's folder." if image else "One from the PlayStation Store goes into the port's folder."))
    if about["encrypted"]:
        key = os.path.expanduser(a.disc_key) if a.disc_key else about["key"] or (state["key"] if state["game"] == source else "")
        if not key or (key != "inside" and not os.path.isfile(key)):
            raise Stop("This disc image is encrypted, and its key is not there. The port has no keys.\n"
                       f"Put the key of your disc beside the image, with the same name: {os.path.splitext(os.path.basename(source))[0]}.dkey or .ird\n"
                       "or: ./setup.sh --game <.iso> --disc-key <file>", 84)
        about["key"] = "" if key == "inside" else os.path.abspath(key)
    if about["license"] and not is_open(about["title_id"]):
        if not about["rap"]:
            raise Stop(f"{game_copy.no_license(about['license'])}\nor: ./setup.sh --game <folder or .pkg> --disc-key <the .rap file>", 84)
        about["key"] = os.path.abspath(about["rap"])
    # another copy that is there stays: it may be the only one the player has
    there = "" if own or linked else game_copy.sfo(os.path.join(DISC, "PS3_GAME")).get("TITLE_ID", "")
    if there and there != about["title_id"]:
        raise Stop(f"{DISC} holds another copy of the game: {game_copy.name(there)}.\nMove that folder away, or delete it when you do not need it, then start Setup again.", 72)
    say(f"  {about['name']}: {os.path.realpath(source)}")
    link = not own and about["kind"] == "disc" and not a.copy_game and (a.link_game or state["link"])
    files = game_files(about) if in_folder and not own and not link else {}
    size = about["bytes"] if image or package else sum(os.path.getsize(f) for n, f in files.items() if not copied(f, os.path.join(DISC, n)))
    absent = [m for m, h in firmware["modules"].items() if sha256(os.path.join(FIRMWARE, m + ".prx")) != h]
    if absent:
        say(f"  the PS3's system software {firmware['version']} ({firmware['bytes'] >> 20} MB) comes from Sony, or from the folder \"Sony files\" if you have put {firmware['file']} there")
    need, free = space_needed(size, absent), shutil.disk_usage(ROOT).free
    for w, n in need:
        say(f"  {n / GB:6.1f} GB for {w}")
    say(f"  {free / GB:6.1f} GB free")
    if free < sum(n for _, n in need) + GB:
        raise Stop(f"There is not enough space: {math.ceil((sum(n for _, n in need) + GB - free) / GB)} GB more are needed on this drive.\n"
                   "Make room, or move the port's folder to another drive. (--link-game leaves a game in a folder where it is instead of copying it.)", 73)
    if a.check:
        return say("\nEverything is there that Setup needs.")
    state["key"] = about["key"]
    if not own:
        state.update(game=os.path.realpath(source), link=bool(link))
    save_state(state)
    say("  No more questions. This takes a while; closing the window is no harm, the next start goes on from there.")

    step(2, "The game's files")
    near = state["game"] or DISC            # what belongs to the copy lies beside where it came from
    if in_folder and not own:
        program(os.path.join(source, "PS3_GAME") if about["kind"] == "disc" else source, title, state, near)     # (before 5.7 GB are copied for nothing)
    if own:
        say("  there already" + (": a link to your copy, which must stay where it is" if linked else ""))
    else:
        if os.path.islink(DISC):
            os.remove(DISC)                 # the link, never what it points to
        os.makedirs(os.path.dirname(DISC), exist_ok=True)
        if link:
            if os.path.isdir(DISC):
                raise Stop(f"{DISC} is a folder with files in it, so no link can take its place.\nMove it away, or start Setup without --link-game.")
            os.symlink(os.path.realpath(source), DISC)
            say(f"  linked: your game must stay in {os.path.realpath(source)}")
        else:
            unfinished = os.path.join(DISC, "PS3_GAME")
            if state["copying"] and state["copying"] != about["title_id"] and os.path.isdir(unfinished) and not game_copy.sfo(unfinished):
                shutil.rmtree(unfinished)   # (another copy's, broken off: the two would mix)
            state["copying"] = about["title_id"]
            save_state(state)
            if image:
                tool("game_image.py", "unpack", source, DISC, *(["--dkey", about["key"]] if about["key"] else []))
            elif package:
                tool("fetch_linux.py", "--pycrypto")
                tool("game_copy.py", "package", source, doing="unpacking your package")
            else:
                copy(files, DISC, "your game")
        try:
            about = look(DISC, state["key"] if about["license"] else "")
        except Stop as e:
            raise Stop(f"The copy is not right: {e}", e.code)
        say("  done")
    title_id = about["title_id"]
    mine = os.path.join(title_id, "USRDIR", "ne.bv")
    if not os.path.isfile(os.path.join(HDD, mine)):
        had = next((h for d in rpcs3_folders() if os.path.isfile(os.path.join(h := os.path.join(d, "dev_hdd0", "game"), mine))), None)
        if had:
            names = [os.path.relpath(os.path.join(top, f), had) for top, _, fs in os.walk(os.path.join(had, title_id)) for f in fs]
            copy({n: os.path.join(had, n) for n in sorted(names, key=lambda n: (n == mine, n))}, HDD, "what the game has installed in RPCS3")

    step(3, "The game's program and the system modules")
    program(os.path.join(DISC, "PS3_GAME"), title, state, near)
    say("  the game's program: right")
    firmware_modules(firmware["modules"])

    step(4, "The build tools")
    env = dict(PORT_JOBS=str(jobs(a)))
    tool("fetch_linux.py", doing="downloading", env=env)
    tool("build_deps.py", doing="compiling glslang", env=env, quiet=True)

    step(5, "Translating and compiling the game")
    compile_game(a, title, state)
    state.update(game="", key="", copying="")
    save_state(state)
    data = start_linux.home_folders()[1]
    if not a.no_menu:
        try:
            menu_entry(data)
        except OSError as e:
            say(f"  no entry in the menu: {e}")
    if not a.no_shaders:                    # never a reason to stop: whatever is missing afterwards the game makes itself
        say("  preparing the shaders for this PC's graphics card (some minutes on a slow PC)")
        try:
            tool("start_linux.py", "--prepare-shaders", doing="preparing the shaders", quiet=True)
        except Stop as e:
            say(f"  The shaders could not be prepared ({e}). The game makes them at its title screen.")
    say(f"\nThe game is ready. Start it with ./setup.sh or tools/play.sh in {ROOT}" + ("" if a.no_menu else ", or from the desktop's menu") + ".")
    say("tools-cache (without python) and deps are only needed to build it again, after an update of the port.")


def main(argv=None):
    global log, stopped
    ap = argparse.ArgumentParser(prog="setup.sh", description="All options are explained in tools/setup.sh", allow_abbrev=False)
    ap.add_argument("--game", "--disc", default="")
    ap.add_argument("--disc-key", default="")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--link-game", action="store_true")
    g.add_argument("--copy-game", action="store_true")
    for o in ("check", "yes", "no-shaders", "no-menu", "is-built"):
        ap.add_argument("--" + o, action="store_true")
    ap.add_argument("--jobs", type=int, default=0)
    a = ap.parse_args(argv)
    if a.is_built:
        if not is_built():
            return 1
        follow_move(start_linux.home_folders()[1])
        return 0
    os.makedirs(LOGS, exist_ok=True)
    path = os.path.join(LOGS, "setup.log")
    if os.path.isfile(path):
        os.replace(path, os.path.join(LOGS, "setup-before.log"))        # (the one with the fault, when Setup is started again)
    log = open(path, "w", encoding="utf-8", errors="replace")
    note(f"{time.strftime('%Y-%m-%d %H:%M:%S')} {ROOT}")
    try:                                                                # what PC this is, as in a report (nobody's name, not the PC's)
        import report_linux
        for fact in report_linux.this_pc().splitlines():
            note("  " + fact)
    except Exception as e:                                              # (the log is no reason to stop)
        note(f"  what PC this is could not be found out: {e}")
    import fcntl
    lock = open(os.path.join(ROOT, "work", "setup.lock"), "w")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        stopped = Stop("Setup is running already.", 69)
        print(stopped)
        return 1
    try:
        if start_linux.is_running():
            raise Stop("The game is running. Close it, then start Setup again.", 69)
        setup(a)
        return 0
    except Stop as e:
        stopped = e
        say(f"\n{e}")
    except (KeyboardInterrupt, EOFError):       # (Ctrl+C, or Ctrl+D at a question)
        say("\nSetup was stopped. Start it again to go on.")
    except OSError as e:
        stopped = Stop(f"Setup stopped: {'the drive is full. Make room and start again' if e.errno == 28 else e}", 73 if e.errno == 28 else 0)
        say(f"\n{stopped}")
    print(f"What it did is in {path}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
