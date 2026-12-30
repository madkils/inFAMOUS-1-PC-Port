"""An update: the newest release goes over this folder, and the game is built again from what is here already. Windows: tools/update_port.ps1

    python3 -I tools/update_port.py [--console]     tools/install_gui.sh --update and F2 > Updates start it. --console: for a terminal
                                     --undo         takes back an update that was cut off. tools/start_linux.py does that before it plays

It says what tools/recomplauncher.py says ("progress <0..1> <text>" and plain lines) and ends with one of recomplauncher.json's "exit_codes".

The version that is here only downloads, checks and unpacks. The rest is done by the NEW version's copy of this script, so that a fault in an old
one never stands in the way:        update_port.py --root <the port's folder> --from <the new version, unpacked>
That line is a promise to every version before: these words keep their meaning.

work/update/download/  the zip, until the update has ended well: a second try does not download it again
            new/       unpacked
            before/    the way back: files/ (what was replaced or is not in the new version), new.txt (what came in addition), game/ (the built
                       game) and a copy of this script. going.txt is there from the first change to the end: whoever finds it while nobody
                       holds "lock" runs that copy with --undo
Never touched: the game, the player's files in the home folder (a copy of saves and settings is made first), and whatever is no file of the port's.
"""
import argparse
import hashlib
import http.client
import os
import re
import shutil
import signal
import subprocess
import sys
import time
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))


# ---------------------------------------------------------------- the way back
# Up to the line "the update": nothing out of the port's other files. After an update that was cut off they are half old, half new

class Folder:
    def __init__(self, root):
        self.root = os.path.realpath(root)
        self.up = os.path.join(self.root, "work", "update")
        self.before = os.path.join(self.up, "before")
        self.going = os.path.join(self.before, "going.txt")
        self.new = os.path.join(self.up, "new")
        self.build = os.path.join(self.root, "work", "port", "build")

    def at(self, *names):
        return os.path.join(self.root, *names)


def hold(path):
    """The open file that says "at work" for as long as this process lives, or None: another one is"""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    f = open(path, "a")
    try:
        try:
            import fcntl
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except ImportError:                 # (the tests run on Windows, too)
            import msvcrt
            f.seek(0)
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        return f
    except OSError:
        f.close()
        return None


def read(path):
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except (OSError, ValueError):
        return ""


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def move(a, b):
    """Never into the old file: bash reads setup.sh while it runs, and goes on with the old one only when the new one is another file"""
    os.makedirs(os.path.dirname(b), exist_ok=True)
    try:
        os.replace(a, b)
    except OSError:                         # (work/ is a link to another drive)
        shutil.copy2(a, b + ".part")
        os.replace(b + ".part", b)
        os.remove(a)


def under(folder):
    """Every file below a folder, as a path from there on, with /. Links to folders are not followed"""
    out = []
    for d, subs, names in os.walk(folder):
        subs[:] = [s for s in subs if s != "__pycache__"]
        out += [os.path.relpath(os.path.join(d, n), folder).replace(os.sep, "/") for n in names]
    return sorted(out)


def programs(folder):
    """The built game: the program and the libraries at the top of the build folder"""
    return [n for n in os.listdir(folder) if n == "InfamousRecomp" or re.search(r"\.so(\.\d+)*$", n)] if os.path.isdir(folder) else []


def undo(p):
    """Cut off itself, it goes on the next time: every step can be done twice"""
    for f in read(os.path.join(p.before, "new.txt")).splitlines():
        if f and os.path.lexists(p.at(f)):
            os.remove(p.at(f))
    for f in under(os.path.join(p.before, "files")):
        move(os.path.join(p.before, "files", f), p.at(f))
    had = programs(os.path.join(p.before, "game"))
    for n in programs(p.build):
        if n not in had:
            os.remove(os.path.join(p.build, n))
    for n in had:
        shutil.copy2(os.path.join(p.before, "game", n), os.path.join(p.build, n + ".part"))
        os.replace(os.path.join(p.build, n + ".part"), os.path.join(p.build, n))
    # the translated code may be the new version's, or half of it: the next build begins with it
    state = p.at("work", "setup.json")
    if os.path.isfile(state):
        write(state + ".part", re.sub(r'("stamp"\s*:\s*")[^"]*', r"\1", read(state)))
        os.replace(state + ".part", state)
    os.remove(p.going)
    shutil.rmtree(p.before, True)


def is_done(p):
    """Everything is in place, and it was built since (by hand, or it was cut off at the very end): that update has only to be ended"""
    version, built = read(p.at("port-version.txt")).splitlines()[1:2], read(p.at("work", "launcher-built-with.txt"))
    return "in place" in read(p.going) and bool(version) and built.startswith(version[0].strip())


def end(p):
    """What the new version does not have goes to work/left-over: it may be the player's"""
    for f in under(os.path.join(p.before, "files")):
        if not os.path.lexists(p.at(f)):
            move(os.path.join(p.before, "files", f), p.at("work", "left-over", f))
    os.remove(p.going)
    for d in (p.before, p.new, os.path.join(p.up, "download")):
        shutil.rmtree(d, True)


def take_back(p):
    """--undo. 0: done, or there is nothing to do; 69: the update is at work"""
    if not os.path.isfile(p.going):
        return 0
    lock = hold(os.path.join(p.up, "lock"))
    if not lock:
        return 69
    try:
        if is_done(p):
            end(p)
        else:
            print("An update was cut off. The version from before it is put back.", flush=True)
            undo(p)
        return 0
    except OSError as e:
        print(f"It could not be put back: {e}", flush=True)
        return 79
    finally:
        lock.close()


# ---------------------------------------------------------------- the update

class Stop(Exception):
    """What went wrong, in words for the player. code: one of recomplauncher.json's"""
    def __init__(self, text, code=79):
        super().__init__(text)
        self.code = code


def code_of(e):
    return e.code if isinstance(e, Stop) else 73 if getattr(e, "errno", 0) == 28 else 79


class Lines:
    """What it says, on the output and in work/logs/update.log"""
    def __init__(self):
        self.console, self.far, self.log, self.open = False, 0.0, None, False

    def note(self, text):
        if self.log:
            self.log.write(text + "\n")

    def say(self, text):
        print(("\n" if self.open else "") + text, flush=True)
        self.open = False
        self.note(text)

    def progress(self, far, text):
        self.far = max(self.far, far)
        text = " ".join(text.split())
        if self.console:
            print(f"\r\033[K{100 * self.far:3.0f} %  {text[:shutil.get_terminal_size().columns - 8]}", end="", flush=True)
            self.open = True
        else:
            print(f"progress {self.far:.3f} {text}", flush=True)


lines = Lines()


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def run(cmd, start):
    """Another of the port's scripts; what it says goes on from here, its progress between start and 1. (exit code, why it stopped)"""
    p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
    why = last = ""
    try:
        for line in p.stdout:
            line = line.rstrip()
            m = re.match(r"progress (\d(?:\.\d+)?) (.*)", line)
            if m and m[2].startswith("Stopped: "):
                why = m[2][9:]
            elif m:
                lines.progress(start + (1 - start) * float(m[1]), m[2])
            elif line and line != why:
                last = line
                lines.say(line)
        code = p.wait()
    except KeyboardInterrupt:               # what was started ends, too, before anything is put back
        p.terminate()
        p.wait()
        raise
    return (code if code in (0, 69, *range(70, 86)) else 79), why or last or f"It ended with {code}."


def download(url, path, size, want):
    if os.path.isfile(path) and sha256(path) == want:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    part, why = path + ".part", ""
    for attempt in range(3):
        time.sleep(0 if url.startswith("http://127.") else 3 * attempt)
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "port-setup"}), timeout=60) as r, open(part, "wb") as f:
                if not r.geturl().startswith(("https://", "http://127.0.0.1:")):
                    raise Stop("The address of the new version leads to one without a safe connection: not used.", 74)
                got = 0
                for b in iter(lambda: r.read(1 << 20), b""):
                    f.write(b)
                    got += len(b)
                    lines.progress(0.01 + 0.09 * min(1, got / size), f"Downloading the new version: {got >> 20} of {-(-size >> 20)} MB")
                    if got > size:
                        break
            if os.path.getsize(part) == size and sha256(part) == want:
                return os.replace(part, path)
            why = "what arrived does not have the size and the hash that GitHub names, so it is not used"
        except OSError as e:
            if e.errno == 28:
                raise
            why = str(getattr(e, "reason", e))
        except http.client.HTTPException as e:
            why = f"the connection was cut ({type(e).__name__})"
        lines.note(f"{url}: {why}")
    raise Stop(f"The new version could not be downloaded: {why}", 74)


def unpack(path, to):
    """With the marks that make a script one that can be started"""
    shutil.rmtree(to, True)
    with zipfile.ZipFile(path) as z:
        for i in z.infolist():
            t = os.path.realpath(os.path.join(to, i.filename))
            if not t.startswith(os.path.realpath(to) + os.sep):
                raise Stop(f"{os.path.basename(path)} holds a file that would land outside its folder: not used.", 74)
            if i.is_dir():
                continue
            os.makedirs(os.path.dirname(t), exist_ok=True)
            with z.open(i) as a, open(t, "wb") as b:
                shutil.copyfileobj(a, b)
            os.chmod(t, 0o755 if (i.external_attr >> 16) & 0o100 or t.endswith(".sh") else 0o644)


def get_new_version(p, check):
    """The newest release into work/update/new, or False: there is nothing newer"""
    lines.progress(0, "Asking GitHub for the newest version")
    try:
        code, _, release = check.newest_release(timeout=30)
    except (OSError, ValueError) as e:
        raise Stop(f"GitHub could not be reached: {getattr(e, 'reason', e)}", 74)
    if code != 200:
        raise Stop("There is no release on GitHub yet." if code == 404 else f"GitHub answered {code}. Try again later.", 74)
    tag = str(release.get("tag_name"))
    version, there = check.number(tag), check.port_zip(release)
    if version and version <= check.number(check.port_version(p.root)):
        return False
    if not version or not there:
        raise Stop(f"The newest version ({tag}) has no file for Linux yet. Try again later.", 74)
    name, url, size, want = there
    # (put together from two pieces: tools/tests/test_export.py wants a hash beside every fixed address)
    if check.api().startswith("https:") and not url.startswith(f"https://github.com/{check.REPO}/releases/" + "download/"):
        raise Stop(f"The file of {tag} is not among this port's own on GitHub: not used.", 74)
    if shutil.disk_usage(p.root).free < 5 * size + (500 << 20):
        raise Stop(f"There is not enough room on the drive for the update: {(5 * size >> 20) + 500} MB.", 73)
    lines.say(f"New version: {tag}, {name}, {-(-size >> 20)} MB")
    file = os.path.join(p.up, "download", name)
    download(url, file, size, want)
    lines.progress(0.10, "Unpacking the new version")
    unpack(file, p.new)
    for f in ("tools/update_port.py", "tools/recomplauncher.py", "tools/setup.sh", "engine/CMakeLists.txt"):
        if not os.path.isfile(os.path.join(p.new, f)):
            raise Stop(f"{name} is not whole ({f} is missing): not used.", 74)
    if check.number(check.port_version(p.new)) != version or '"--from"' not in read(os.path.join(p.new, "tools", "update_port.py")):
        raise Stop(f"{name} is not the version it is named after: not used.", 74)
    return True


def keep_player_files(start_linux):
    """The saves and settings are not touched by an update. The copy is for a new version that would do something wrong with them"""
    settings, data, _ = start_linux.home_folders()
    try:
        start_linux.backup_saves(os.path.join(data, "gamedata", "dev_hdd0", "home", "00000001", "savedata"), os.path.join(data, "saves-backup"))
        for f in ("settings.ini", "input.toml"):
            if os.path.isfile(os.path.join(settings, f)):
                os.makedirs(os.path.join(data, "before-update"), exist_ok=True)
                shutil.copy2(os.path.join(settings, f), os.path.join(data, "before-update", f))
    except OSError as e:
        lines.say(f"No new copy of your saves and settings this time: {e}")


# the player's, or made here: nothing of a zip goes there
THEIRS = re.compile(r"(game|work|eboot|firmware|deps|tools-cache|saves-backup|import-saves|recompdata|mods|play|Sony files)/|(config\.local\.json|settings\.ini|input\.toml|port-version\.txt)$")


def install(p, source, check, start_linux):
    """source over p.root. From going.txt on, every way out of here but the last one leads through undo()"""
    lines.progress(0.12, "Keeping a copy of your saves and settings")
    keep_player_files(start_linux)
    lines.progress(0.13, "Comparing the new version with this one")
    there = [f for f in under(source) if not THEIRS.match(f)]
    have = set(there)                       # (Linux sees capitals: a name counts as it is written)
    folders = {"/".join(f.split("/")[:n]) for f in there for n in range(1, f.count("/") + 1)}
    for d in sorted(folders):
        if os.path.islink(p.at(d)):
            raise Stop(f"{p.at(d)} is a link to another folder. An update does not write there: put the port's own folder back in its place.", 78)
    add = [f for f in there if not os.path.lexists(p.at(f))]
    # (the others keep their time: nothing is compiled again for them)
    change = [f for f in there if os.path.lexists(p.at(f)) and (not os.path.isfile(p.at(f)) or sha256(p.at(f)) != sha256(os.path.join(source, f)))]
    # The build takes every source file it finds, so what the new version does not have must not stay there
    gone = [f"{d}/{f}" for d in ("engine", "port", "natives", "titles") if d in folders for f in under(p.at(d)) if f"{d}/{f}" not in have]

    shutil.rmtree(p.before, True)
    for d in ("files/work", "game"):
        os.makedirs(os.path.join(p.before, d))
    for n in programs(p.build):
        shutil.copy2(os.path.join(p.build, n), os.path.join(p.before, "game", n))
    for f in ("port-version.txt", "work/launcher-built-with.txt"):
        if os.path.isfile(p.at(f)):
            shutil.copy2(p.at(f), os.path.join(p.before, "files", f))
    shutil.copy2(os.path.abspath(__file__), os.path.join(p.before, "update_port.py"))
    write(os.path.join(p.before, "new.txt"), "".join(f + "\n" for f in add))
    was, now = check.port_version(p.root), check.port_version(source)
    try:
        write(p.going, f"{was} to {now}\n")
        lines.progress(0.14, "Putting the new version in place")
        for f in gone:
            move(p.at(f), os.path.join(p.before, "files", f))
        for f in change + add:
            if os.path.lexists(p.at(f)):
                move(p.at(f), os.path.join(p.before, "files", f))
            move(os.path.join(source, f), p.at(f))
            os.utime(p.at(f))
        shutil.copyfile(os.path.join(source, "port-version.txt"), p.at("port-version.txt.part"))
        os.replace(p.at("port-version.txt.part"), p.at("port-version.txt"))
        write(p.going, f"{was} to {now}: in place\n")
        lines.say(f"{len(change)} files changed, {len(add)} are new, {len(gone)} are not in this version any more" + (" (they are in work/left-over)" if gone else ""))
        code, why = run(["bash", p.at("tools", "setup.sh"), "--prepare", "--own-folders"], 0.15)
    except (OSError, KeyboardInterrupt) as e:
        code, why = code_of(e), str(e) or "It was stopped."
    if code:
        signal.signal(signal.SIGTERM, signal.SIG_IGN)
        lines.progress(lines.far, "Putting the version from before back")
        why = why.rstrip(". ") + "."
        try:
            undo(p)
            why += f" The version you had ({was}) is back: you can play it, and update later."
        except OSError as e:
            why += f" The version you had could not be put back: {e}. The next start of the game tries it again."
        raise Stop(why, code)
    end(p)
    lines.progress(1, f"Ready to play: {now}")


def update(p, source):
    sys.path.insert(0, HERE)                # (all of it now: these files are about to be replaced)
    import start_linux
    import update_check as check
    by = "" if source else check.updates_by(p.root)
    if by:
        raise Stop({"recomplauncher": "RecompLauncher installed this copy and installs its new versions, too.", "git": "This folder is a git checkout: update it with git."}.get(
            by, "This folder does not say which version it is (port-version.txt), so it cannot be updated. Unpack the newest zip into a new folder."))
    lock = hold(os.path.join(p.up, "lock"))
    if not lock:
        raise Stop("An update is at work in this folder already.", 69)
    try:
        os.makedirs(p.at("work", "logs"), exist_ok=True)
        lines.log = open(p.at("work", "logs", "update.log"), "a" if source else "w", encoding="utf-8", errors="replace", buffering=1)
        lines.note(f"{time.strftime('%Y-%m-%d %H:%M:%S')} {os.path.abspath(__file__)}")
        for _ in range(20):                 # (it may be ending just now)
            game = hold(os.path.join(start_linux.home_folders()[1], "running.lock"))
            if game:
                break
            time.sleep(0.5)
        else:
            raise Stop("The game is open. Close it, then start the update again.", 69)
        game.close()                        # (not kept: the build makes the shaders with tools/start_linux.py, which wants it)
        if source:
            return install(p, os.path.realpath(source), check, start_linux)
        if not get_new_version(p, check):
            return lines.progress(1, f"This is the newest version already: {check.port_version(p.root)}")
    finally:
        lock.close()
    lines.log.close()                       # the new version's own script has the log and the lock from here on
    lines.log = None
    code, why = run([sys.executable, "-I", os.path.join(p.new, "tools", "update_port.py"), "--root", p.root, "--from", p.new], 0)
    if os.path.isfile(p.going):             # it did not come to its end
        subprocess.run([sys.executable, "-I", os.path.join(p.before, "update_port.py"), "--root", p.root, "--undo"])
        code = code or 79
    if code:
        raise Stop(why, code)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=os.path.dirname(HERE))
    ap.add_argument("--from", dest="source", default="")
    ap.add_argument("--undo", action="store_true")
    ap.add_argument("--console", action="store_true")
    a = ap.parse_args()
    p = Folder(a.root)
    if a.undo:
        return take_back(p)
    if not a.source and os.path.isfile(p.going):
        code = subprocess.run([sys.executable, "-I", os.path.join(p.before, "update_port.py"), "--root", p.root, "--undo"]).returncode
        if not code:                        # (this file may be another one now)
            return subprocess.run([sys.executable, "-I"] + sys.argv).returncode
        if code != 69:
            return code
    lines.console = a.console

    def stop(*_):
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, stop)     # the window's "Stop": the way back begins at once
    try:
        update(p, a.source)
        code = 0
    except (Stop, OSError, KeyboardInterrupt, zipfile.BadZipFile) as e:
        code, why = code_of(e), str(e) or "It was stopped."
        lines.note(f"Stopped ({code}): {why}")
        if a.console:
            lines.say("The update stopped: " + why)
        else:
            lines.progress(lines.far, "Stopped: " + why)
            print(why, file=sys.stderr)
    if a.console:
        print()
    return code


if __name__ == "__main__":
    sys.exit(main())
