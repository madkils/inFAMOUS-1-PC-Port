#!/usr/bin/env python3
"""./setup.sh --report: the logs of the last starts and of Setup in one zip file, without the names and folders of this PC, for a report on
GitHub. It sends nothing: whoever reports looks into the zip and attaches it there. (Windows: tools/report.ps1)

    python3 tools/report_linux.py [--out <folder>]        by itself the desktop, else work/reports in the port's folder

In it: pc.txt (system, processor, memory, graphics cards, version of the port, space), settings.ini, the game's logs, Setup's logs, crash.txt
and the text of the newest debug report (Ctrl+F4). Never a save, a picture or a file of the game.
Taken out: the port's folder (<port>), the player's files (<data>), the game's (<game>), the home folder (<home>), of every other folder of a
person, in the home folder or elsewhere, all but the file's name, the names of the user and the PC, of sound devices (they often carry their
owner's name), e-mail addresses, addresses of computers.
"""
import argparse
import glob
import os
import platform
import re
import shutil
import subprocess
import sys
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import start_linux   # noqa: E402

ROOT = os.path.dirname(HERE)
MOST = 6 << 20      # of a log: its first quarter and its newest rest
# names that say nothing about anybody stay: they are ordinary words of a log
PLAIN = {"user", "users", "admin", "root", "home", "owner", "public", "default", "game", "games", "gamer", "player", "port", "setup", "deck", "steam", "steamdeck",
         "bazzite", "linux", "localhost", "ubuntu", "fedora", "debian", "arch", "archlinux", "cachyos", "nobara", "mint", "manjaro", "desktop", "laptop"}


def first(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read(1 << 20).strip()
    except OSError:
        return ""


def hider(folders, users, hosts):
    """-> a function that takes private things out of a text. folders: [(path, what stands there instead)]"""
    rules = []
    for p, to in sorted(((p.rstrip("/"), to) for p, to in folders if p and p.count("/") > 1), key=lambda x: -len(x[0])):
        rules.append((r"(?<![\w.-])" + "/+".join(re.escape(x) for x in p.split("/")) + r"(?![\w-])", to))
    rules += [
        # a person's own folders have names, too; the hidden ones (.config, .local) are everybody's
        (r"(?<=<home>/)(?!\.)((?:(?!, )[^/'\"<>|:\r\n])*[^/'\"<>|:\s]/+)+", "<folder>/"),
        # CMake's names for what it compiled: its own folder, then the port's with other signs in it
        (r"(?<=\.dir)/(?:[^/'\"\r\n]+/)+?(?=(?:engine|natives|port|work|deps|tools-cache)/)", "/<port>/"),
        # what else lies in a person's folders or on their drives: only the last name (the game's own paths begin with /dev_ and stay)
        (r"(?<![\w.>-])/+(var/+home|home|root|run/+media|run/+user|media|mnt|srv)/+([^/'\"<>|:\r\n]*[^/'\"<>|:\s]/+)*", "<folder>/"),
        (r"(?m)^(\[cellAudio\] (?:output: |  ))(?!system default)[^\r\n]+", r"\1<sound device>"),
        (r"(PS3_AUDIO_DEVICE=)(?!: )[^\r\n]+?(: no such output[^\r\n]*)?(?=\r|\n|\Z)", r"\1<sound device>\2"),
        (r"(?mi)^([^\r\n=]{0,80}(?:token|password|secret|api_?key)[^\r\n=]{0,40}=)[^\r\n]+", r"\1<removed>"),
        (r"[\w.+-]+@[\w-]+(\.[\w-]+)+", "<e-mail>"),
        (r"(?<![\w.])(192\.168|10\.\d{1,3}|172\.(1[6-9]|2\d|3[01]))(\.\d{1,3}){2}(?![\w.])", "<address>"),
    ]
    names = {n: "<pc>" for n in hosts} | {n: "<user>" for n in users}
    for n in sorted((n for n in names if len(n) > 2 and n.lower() not in PLAIN), key=len, reverse=True):
        rules.append((r"(?i)(?<![a-z0-9])" + re.escape(n) + r"(?![a-z0-9])", names[n]))
    rules = [(re.compile(r), to) for r, to in rules]

    def hide(text):
        for r, to in rules:
            text = r.sub(to, text)
        return text
    return hide


def private():
    """What this PC's names and folders are"""
    settings, data, cache = start_linux.folders()
    home = os.path.expanduser("~")
    folders = [(ROOT, "<port>"), (data, "<data>"), (settings, "<settings>"), (cache, "<cache>"), (home, "<home>")]
    disc = os.path.join(ROOT, "game", "disc")
    if os.path.islink(disc):
        folders.append((os.path.realpath(disc), "<game>"))
    folders += [(os.path.realpath(p), to) for p, to in folders]
    users, host = [os.path.basename(home), os.environ.get("USER", "")], platform.node()
    try:
        import pwd
        me = pwd.getpwuid(os.getuid())
        users += [me.pw_name, me.pw_gecos.split(",")[0]]
    except (ImportError, KeyError):
        pass
    return folders, users, [host, host.split(".")[0]]


def read_log(path):
    """A file that may still be written to; of a long one the start and the newest part, cut at line ends"""
    with open(path, "rb") as f:
        size = f.seek(0, 2)
        f.seek(0)
        if size <= MOST:
            return f.read().decode("utf-8", "replace")
        a = f.read(MOST // 4)
        f.seek(size - MOST * 3 // 4)
        z = f.read()
    left = f"[report: {(size - MOST) / (1 << 20):.1f} MB left out here]\n"
    return a[:a.rfind(b"\n") + 1].decode("utf-8", "replace") + left + z[z.find(b"\n") + 1:].decode("utf-8", "replace")


def this_pc():
    def version():
        m = re.search(r"^project\(\w+ VERSION ([\d.]+)", first(os.path.join(ROOT, "port", "CMakeLists.txt")), re.M)
        return f"{m[1] if m else ''} ({', '.join(first(os.path.join(ROOT, 'port-version.txt')).splitlines()) or 'a copy of the repository'})"

    def system():
        m = re.search(r'^PRETTY_NAME="?([^"\n]+)', first("/etc/os-release"), re.M)
        return f"{m[1] if m else 'Linux'}, kernel {platform.release()}, {' '.join(platform.libc_ver())}"

    def cpu():
        t = first("/proc/cpuinfo")
        flags = set(re.search(r"^flags\s*:(.*)", t, re.M)[1].split())
        name = re.search(r"^model name\s*:\s*(.*)", t, re.M)[1]            # (not inside the braces: Python before 3.12 refuses a backslash there)
        return f"{name}, {os.cpu_count()} threads, AVX2 {'yes' if 'avx2' in flags else 'no'}"

    def cards():
        out = []
        for d in sorted(glob.glob("/sys/class/drm/card[0-9]*/device")):
            if not os.path.isfile(d + "/vendor"):
                continue
            v, driver = first(d + "/vendor"), os.path.basename(os.path.realpath(d + "/driver"))
            name = {"0x1002": "AMD", "0x10de": "NVIDIA", "0x8086": "Intel"}.get(v, v)
            if (text := f"{name} {first(d + '/device')}, driver {driver}") not in out:
                out.append(text)
        nv = first("/sys/module/nvidia/version")
        log = first(os.path.join(start_linux.folders()[1], "logs", "game.log"))
        used = re.search(r"\[port\] graphics card \d+ \(in use\): (.*)", log)
        return "; ".join(out + ([f"NVIDIA's driver {nv}"] if nv else []) + ([f"the game took: {used[1]}"] if used else []))

    def drive():
        best = max((x.split() for x in first("/proc/mounts").splitlines() if (ROOT + "/").startswith(x.split()[1].replace("\\040", " ").rstrip("/") + "/")),
                   key=lambda x: len(x[1]))
        return f"{best[2]}, {shutil.disk_usage(ROOT).free >> 30} GB free"
    rows = {
        "port": version, "system": system, "processor": cpu, "graphics": cards, "drive of the port": drive,
        "PC": lambda: " ".join(first("/sys/devices/virtual/dmi/id/" + n) for n in ("sys_vendor", "product_name")),
        "desktop": lambda: ", ".join(f"{k}={os.environ[k]}" for k in ("XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP", "SDL_VIDEODRIVER", "MESA_VK_WSI_DEBUG") if os.environ.get(k)),
        "memory": lambda: f"{os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') / (1 << 30):.0f} GB",
        "laptop": lambda: "yes, it has a battery" if any(first(p) == "Battery" for p in glob.glob("/sys/class/power_supply/*/type")) else "no battery",
        "built": lambda: time.strftime("%Y-%m-%d %H:%M", time.localtime(os.path.getmtime(os.path.join(ROOT, "work", "port", "build", "InfamousRecomp")))),
    }
    out = []
    for k, get in rows.items():
        try:
            out.append(f"{k}: {get() or 'unknown'}")
        except Exception:                   # (whatever this PC has not or does otherwise: the logs are what counts)
            out.append(f"{k}: unknown")
    return "\n".join(out) + "\n"


def sources():
    settings, data, _ = start_linux.folders()
    out = {"settings.ini": os.path.join(settings, "settings.ini")}
    out.update({n: os.path.join(data, "logs", n) for n in ("game.log", "game-out.log", "game-before.log", "shaders.log")})
    logs = sorted(glob.glob(os.path.join(glob.escape(ROOT), "work", "logs", "*.log")), key=os.path.getmtime, reverse=True)[:20]
    out.update({"setup/" + os.path.basename(p): p for p in logs})
    debug = os.path.join(glob.escape(ROOT), "work", "debug-reports")
    out["edition.txt"] = os.path.join(ROOT, "work", "edition", "report.txt")        # how well this copy's program fits (tools/edition.py)
    out["crash.txt"] = os.path.join(ROOT, "work", "debug-reports", "crash.txt")
    texts = [p for p in glob.glob(os.path.join(debug, "**", "*.txt"), recursive=True) if not os.path.basename(p).startswith("crash")]
    if texts:
        out["debug-report.txt"] = max(texts, key=os.path.getmtime)
    return out


def desktop():
    try:
        d = subprocess.run(["xdg-user-dir", "DESKTOP"], capture_output=True, text=True, timeout=5).stdout.strip()
        if os.path.isdir(d) and os.path.realpath(d) != os.path.realpath(os.path.expanduser("~")):
            return d
    except (OSError, subprocess.SubprocessError):
        pass
    return os.path.join(ROOT, "work", "reports")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default="")
    a = ap.parse_args()
    out = os.path.abspath(a.out or desktop())
    os.makedirs(out, exist_ok=True)
    hide, files, none = hider(*private()), {"pc.txt": this_pc()}, []
    for n, p in sources().items():
        try:
            files[n] = read_log(p)
        except FileNotFoundError:
            none.append(n)
        except OSError as e:
            files[n] = f"[report: could not be read: {e.strerror}]\n"
    path = os.path.join(out, time.strftime("inFAMOUS-report-%Y-%m-%d-%H%M%S.zip"))
    with zipfile.ZipFile(path, "x", zipfile.ZIP_DEFLATED) as z:
        for n, t in files.items():
            z.writestr(n, hide(t))
        # how a program is built that the port does not know yet, in hashes: no text of this PC's and nothing of the game (tools/edition.py)
        shape = os.path.join(ROOT, "work", "edition", "program.shape")
        if os.path.isfile(shape) and os.path.getsize(shape) < 8 << 20:
            z.write(shape, "edition.shape")
            files["edition.shape"] = ""
    print(hide(files["pc.txt"]))
    print(f"The report: {path}")
    print(f"In it: {', '.join(files)}" + (f". Not there: {', '.join(none)}" if none else ""))
    print("Names and folders of this PC are taken out. Look into it if you like, nothing was sent. Attach it to a report on GitHub (docs/TESTING.md).")


if __name__ == "__main__":
    main()
