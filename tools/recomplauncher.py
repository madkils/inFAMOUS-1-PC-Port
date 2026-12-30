"""RecompLauncher's setup step on Linux ("setup.sh --prepare", recomplauncher.json): tools/setup_linux.py without a terminal and without
questions. tools/setup.sh starts it. What tools/recomplauncher.ps1 is on Windows, with the same lines and the same exit codes.

    --game=<folder or .iso>   the player's copy; without it the one that this folder keeps (game/disc)
    --disc-key=<file>         the key of an encrypted disc image
The windows of tools/install_gui.sh use it, too, with
    --own-folders             the player's files stay where ./setup.sh puts them (tools/start_linux.py), no recompdata; and an entry in the desktop's menu
    --link-game               a game in a folder is used where it is, not copied
    --check                   only look at this PC and the game: the same lines and codes, nothing is changed

On its output: "progress <0..1> <text>", "wrong-input <id> <reason>" (the ids of recomplauncher.json's inputs), and Setup's own lines. The
whole log is work/logs/setup.log.
"""
import argparse
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import setup_linux   # noqa: E402

ROOT = setup_linux.ROOT
STAMP = os.path.join(ROOT, "work", "launcher-built-with.txt")       # recomplauncher.json's "done": there when the game is built, and with what
# where each step begins (0 to 1): [1/5] to [5/5], the shaders; and the parts of the fifth. By the time they take, roughly
STEPS = (0, 0, .01, .10, .13, .35, .95, 1)
PARTS = (.35, .36, .44, .46, .49, .52, .72, .95, .95)


class Lines:
    """Every line that Setup would show, turned into the launcher's"""

    def __init__(self, out=None):
        self.out = out or sys.stdout
        self.step = self.part = 0
        self.title, self.detail, self.said = "Getting ready", "", ""
        self.files, self.within, self.far, self.when = [], 0.0, 0.0, 0.0

    def line(self, text):
        print(text, file=self.out, flush=True)

    def progress(self, far, text):
        self.line(f"progress {far:.3f} {' '.join(text.split())}")

    def __call__(self, text, passing):
        text = text.strip()
        if not text:
            return
        m = re.match(r"\[(\d)/5\] (.+)", text)
        if m:
            self.step, self.title, self.detail, self.within = int(m[1]), m[2], "", 0.0
        elif passing:
            self.detail, self.within = text, 0.0
            m, percent = re.search(r"(\d+(?:\.\d+)?)\s*(?:[KMG]?B)?\s+of\s+(\d+(?:\.\d+)?)", text), re.search(r"(\d+)\s*%", text)
            if m and float(m[2]):
                self.within = min(1.0, float(m[1]) / float(m[2]))
            elif percent:
                self.within = min(1.0, int(percent[1]) / 100)
            name = text.split(":")[0]
            if self.step == 4 and name not in self.files:
                self.files.append(name)
        else:
            self.line(text)
            if text.startswith("preparing the shaders"):
                self.step, self.title = 6, "Preparing the shaders for this PC's graphics card"
            elif self.step == 5 and re.search(r": done( before| \()", text):
                self.part += 1
            else:
                return
            self.detail, self.within = "", 0.0
        start, end = STEPS[self.step:self.step + 2]
        within = self.within
        if self.step == 5:
            start, end = PARTS[self.part:self.part + 2]
        elif self.step == 4 and self.files:                 # (about a dozen downloads)
            within = min(1.0, (len(self.files) - 1 + within) / 12)
        self.far = max(self.far, start + (end - start) * within)        # never backwards
        words = f"{self.title}: {self.detail}" if self.detail else self.title
        if words != self.said and (not passing or time.time() - self.when >= 0.5):
            self.progress(self.far, words)
            self.said, self.when = words, time.time()


def stop(lines, code, why):
    why = " ".join(why.split())
    if code in (71, 72, 84):
        lines.line(f"wrong-input {'disckey' if code == 84 else 'game'} {why}")
    lines.progress(lines.far, "Stopped: " + why)
    print(why, file=sys.stderr)
    return code


def version():
    try:
        with open(os.path.join(ROOT, "port-version.txt"), encoding="utf-8") as f:
            return f.read().splitlines()[1]
    except (OSError, IndexError):
        return ""


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter, allow_abbrev=False)
    ap.add_argument("--game", default="")
    ap.add_argument("--disc-key", default="")
    for o in ("own-folders", "link-game", "check"):
        ap.add_argument("--" + o, action="store_true")
    a, _ = ap.parse_known_args()                            # (the licenses that Windows asks about mean nothing here)
    lines = Lines()
    lines.progress(0, "Looking at this PC and your game")
    now = version()
    try:
        with open(STAMP, encoding="utf-8") as f:
            had = f.read().strip()
    except OSError:
        had = ""
    disc = os.path.join(setup_linux.DISC, "PS3_GAME", "PARAM.SFO")
    if now and had == now and os.path.isfile(setup_linux.ELF) and os.path.isfile(disc) and setup_linux.is_built():
        lines.line("progress 1 Already built")
        return 0
    if os.path.exists(STAMP) and not a.check:               # a build that is cut short never looks finished
        os.remove(STAMP)
    if a.own_folders:
        os.environ.pop("RECOMPLAUNCHER_DATA", None)
    else:                                                   # the player's files belong into the launcher's folder from the start, whoever starts the game later
        os.makedirs(os.environ.setdefault("RECOMPLAUNCHER_DATA", os.path.join(ROOT, "recompdata")), exist_ok=True)

    setup_linux.tell = lines
    code = setup_linux.main(["--yes"] + ([] if a.own_folders else ["--no-menu"]) + (["--link-game"] if a.link_game else []) + (["--check"] if a.check else [])
                            + (["--game", a.game] if a.game else []) + (["--disc-key", a.disc_key] if a.disc_key else []))
    if code:
        e = setup_linux.stopped
        why = str(e or "Setup was stopped")
        return stop(lines, (e and e.code) or (74 if re.search("could not be downloaded|internet connection", why) else 79), why)
    if a.check:
        return 0
    with open(STAMP, "w", encoding="utf-8") as f:
        f.write(now + "\n")
    lines.progress(1, "Ready to play")
    return 0


if __name__ == "__main__":
    sys.exit(main())
