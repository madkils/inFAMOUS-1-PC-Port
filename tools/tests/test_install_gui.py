"""The installer with windows for Linux (tools/install_gui.sh), its two programs (tools/launcher), Steam's list of games (tools/steam_shortcut.py) and,
on Windows, the desktop's shortcut (tools/shortcut.ps1).
From any system: stand-ins for zenity, kdialog, Setup and the game play the player in a made-up folder of the port, and the Steam folder is made up,
too. On Windows Git's bash runs it. Half a minute.
    python -I tools/tests/test_install_gui.py
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path[:0] = [TOOLS, os.path.join(TOOLS, "launcher")]
import build as launcher  # noqa: E402
import port_paths  # noqa: E402
import steam_shortcut as steam  # noqa: E402

BASH = shutil.which("bash")
if os.name == "nt":                     # Git's; the one in System32 belongs to another system
    up, BASH = os.path.dirname(shutil.which("git") or ""), None
    while up and not BASH and os.path.dirname(up) != up:
        up = os.path.dirname(up)
        BASH = next((b for b in [os.path.join(up, "bin", "bash.exe")] if os.path.isfile(b) and os.path.isdir(os.path.join(up, "usr"))), None)


class Case(unittest.TestCase):
    def setUp(self):
        self.d = os.path.realpath(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.d, True)

    def put(self, name, text=""):
        f = os.path.join(self.d, *name.split("/"))
        os.makedirs(os.path.dirname(f), exist_ok=True)
        with open(f, "wb") as h:
            h.write(text if isinstance(text, bytes) else text.encode())
        os.chmod(f, 0o755)
        return f

    def get(self, name):
        try:
            with open(os.path.join(self.d, *name.split("/")), encoding="utf-8", errors="replace") as f:
                return f.read()
        except OSError:
            return ""


# $T = the made-up world. Every window is a line in $T/windows and takes a line of $T/answers: "<exit code> <what it prints>"
ANSWER = r'''
IFS= read -r line <"$T/answers" || line="1 nobody answered"
sed -i 1d "$T/answers"
[ "${line#* }" = "$line" ] || printf '%s\n' "${line#* }"
exit "${line%% *}"
'''
ZENITY = r'''#!/usr/bin/env bash
printf '%s\n' "zenity $*" | tr '\n' ' ' >>"$T/windows"; echo >>"$T/windows"
if [ "$1" = --progress ]; then
    [ ! -e "$T/cancel" ] || { rm "$T/cancel"; grep -q Half; exit 1; }
    exec cat >>"$T/bar"
fi''' + ANSWER
KDIALOG = r'''#!/usr/bin/env bash
printf '%s\n' "kdialog $*" | tr '\n' ' ' >>"$T/windows"; echo >>"$T/windows"
[ "$3" != --progressbar ] || { echo "org.kde.kdialog-7 /ProgressDialog"; exit; }''' + ANSWER
QDBUS = r'''#!/usr/bin/env bash
echo "$*" >>"$T/bar"
[ "$3" != wasCancelled ] || echo false'''
PYTHON = r'''#!/usr/bin/env bash
file="$2"; [ ! -f "$file" ] || file="$(cygpath -m "$file" 2>/dev/null || echo "$file")"      # (Git's bash leaves a path with a $ in it as it is)
exec "PYTHON" "$1" "$file" "${@:3}"'''
# Setup: takes a line of $T/setup: "<exit code> <what it says>"
SETUP = r'''#!/usr/bin/env bash
echo "setup $*" >>"$T/calls"
IFS= read -r line <"$T/setup"; sed -i 1d "$T/setup"
[ "$line" != wait ] || { sleep 40 & echo $! >"$T/child"; }
echo "progress 0 Getting ready"; echo "a line of its own"; printf 'progress 0.3'; sleep 0.7; echo "50 Half & <way>"; sleep 0.7
[ ! -e "$T/slow" ] || sleep 2
case "$line" in
    wait) wait; echo "not stopped" >>"$T/calls" ;;
    0*) echo "${line#* }"; [ "${!#}" != --check ] || exit 0
        mkdir -p work/port/build; printf '#!/bin/sh\n' >work/port/build/InfamousRecomp; chmod +x work/port/build/InfamousRecomp; : >"$T/current"; echo "progress 1.000 Ready to play" ;;
    *) echo "progress 0.350 Stopped: ${line#* }" ;;
esac
exit "${line%% *}"'''


@unittest.skipUnless(BASH, "no bash here")
class Windows(Case):
    def setUp(self):
        super().setUp()
        self.port = os.path.join(self.d, "Spiele ü [1] $x عربي")
        for f, text in {"zenity": ZENITY, "python3": PYTHON.replace("PYTHON", sys.executable.replace(os.sep, "/"))}.items():
            self.put("bin/" + f, text)
        log = "import os, sys\ndef log(*a):\n    with open(os.path.join(os.environ['T'], 'calls'), 'a') as f:\n        print(*a, file=f)\n"
        there = "sys.exit(not os.path.exists(os.path.join(os.environ['T'], '{}')))\n"
        for f, text in {"setup.sh": SETUP, "play.sh": '#!/usr/bin/env bash\necho "play $*" >>"$T/calls"', "setup_linux.py": log + there.format("current"),
                        "steam_shortcut.py": log + "log('steam', *sys.argv[1:])\nif sys.argv[1] == 'users':\n    print('11\\tone\\n22\\ttwo')\nelse:\n"
                                             "    print('Added.' if '--close-steam' in sys.argv else 'Steam is running.')\n    sys.exit(0 if '--close-steam' in sys.argv else 3)\n",
                        "update_port.py": log + "log('update')\nprint('progress 0.5 Half', flush=True)\n"}.items():
            self.put(f"{os.path.basename(self.port)}/tools/{f}", text)
        shutil.copy(os.path.join(TOOLS, "install_gui.sh"), os.path.join(self.port, "tools"))

    def run_it(self, *args, answers=(), setup=(), text=None, **env):
        self.put("answers", "".join(a + "\n" for a in answers))
        self.put("setup", "".join(a + "\n" for a in setup))
        for f in ("calls", "windows", "bar"):
            self.put(f)
        env = {**os.environ, "HOME": os.path.join(self.d, "home"), "T": self.d.replace("\\", "/"), "DISPLAY": ":9", "LC_ALL": "C.UTF-8", **env,
               "PATH": os.pathsep.join([os.path.join(self.d, "bin"), os.environ["PATH"]])}
        p = subprocess.run([BASH, "tools/install_gui.sh", *args], cwd=self.port, env=env, input=(text or "").encode(), capture_output=True, timeout=60)
        self.said = (p.stdout + p.stderr).decode("utf-8", "replace")
        self.assertEqual((self.get("answers"), "nobody answered" in self.get("bar") + self.said), ("", False), self.said + self.get("windows"))
        return p.returncode, [c for c in self.get("calls").splitlines() if c != "steam users"]

    def windows(self, kind):
        return [w for w in self.get("windows").splitlines() if f" --{kind} " in w]

    LOOK, BUILD = "setup --prepare --own-folders --check", "setup --prepare --own-folders"

    def test_first_time(self):
        """a copy that is on this PC, built, played"""
        code, calls = self.run_it(answers=["0", "0", "0 play"], setup=["0 found on this PC: /games/in <F> & 1", "0"])
        self.assertEqual((code, calls), (0, [self.LOOK, self.BUILD + " --game=/games/in <F> & 1", "play "]), self.said)
        self.assertIn("/games/in &lt;F&gt; &amp; 1", self.windows("question")[1])
        self.assertRegex(self.get("bar"), r"(?s)0\n# Getting ready.*\n35\n# Half &amp; &lt;way&gt;\\n0 min so far\n")
        self.assertEqual(self.windows("error"), [])

    def test_questions(self):
        """no copy is found; a folder, used where it is, is another edition; then an image that needs its key"""
        game = os.path.dirname(os.path.dirname(self.put("my games/PS3_GAME/PARAM.SFO"))).replace("\\", "/")
        code, calls = self.run_it(
            answers=["0", "0 folder", "0 " + game, "0 link", "0", "0 file", "0 /g/a b.iso", "0", "0 /g/k.dkey", "1"],
            setup=["71 No game was chosen.", "72 This one <cannot> be used.", "84 It needs its key.", "0"])
        self.assertEqual((code, calls), (0, [self.LOOK, f"{self.BUILD} --game={game} --link-game", self.BUILD + " --game=/g/a b.iso",
                                             self.BUILD + " --game=/g/a b.iso --disc-key=/g/k.dkey"]), self.said)
        self.assertEqual(len(self.windows("error")), 1)
        self.assertIn("This one &lt;cannot&gt; be used.", self.windows("error")[0])
        self.assertIn("It needs its key.", self.windows("info")[0])

    def test_stops(self):
        """a fault is told in Setup's words; no to the first question asks nothing more"""
        code, calls = self.run_it(answers=["0", "0"], setup=["0", "79 The build stopped: x"])
        self.assertEqual((code, calls), (1, [self.LOOK, self.BUILD]))
        self.assertIn("--text=The build stopped: x  What is done so far stays", self.windows("error")[0])
        code, calls = self.run_it(answers=["0", "0"], setup=["77 No Vulkan driver."])
        self.assertEqual((code, calls), (1, [self.LOOK]))
        self.assertEqual(self.run_it(answers=["1"]), (1, []))

    def test_cancel(self):
        """Cancel ends Setup and all that it has started; "Go on" goes on"""
        def cancel(answer):
            self.put("current")
            self.put(os.path.basename(self.port) + "/work/port/build/InfamousRecomp", "#!/bin/sh\n")
            self.put("cancel")
            self.put("slow")
            return self.run_it(answers=["0 rebuild", answer, "1"], setup=["wait" if answer == "0" else "0"])
        t = time.time()
        code, calls = cancel("0")
        self.assertEqual((code, calls), (0, [self.BUILD]), self.said)
        self.assertLess(time.time() - t, 25)
        self.assertEqual(self.windows("error"), [])
        child = self.get("child").strip()
        self.assertTrue(child)
        self.assertNotEqual(subprocess.run([BASH, "-c", f"kill -0 {child}"], capture_output=True).returncode, 0)
        self.assertEqual(cancel("1"), (0, [self.BUILD]))
        self.assertEqual(len(self.windows("progress")), 2)

    def test_built(self):
        """Play plays at once; when the port is newer than what was built with it, it asks. Steam; the update"""
        here = os.path.basename(self.port)
        self.put(here + "/work/port/build/InfamousRecomp", "#!/bin/sh\n")
        code, calls = self.run_it("--play", answers=["1"])
        self.assertEqual((code, calls), (0, []))
        self.assertRegex(self.windows("list")[0], "newer than the game.* TRUE rebuild ")
        self.put("current")
        self.assertEqual(self.run_it("--play", "--fullscreen"), (0, ["play --fullscreen"]))
        code, calls = self.run_it(answers=["0 steam", "0 22", "0", "0", "1"])
        self.assertEqual((code, calls), (0, ["steam add --user 22", "steam add --user 22 --close-steam"]), self.said)
        self.assertIn("--text=Added.", self.windows("info")[0])
        self.assertNotIn(" update ", self.windows("list")[0])
        self.put(here + "/tools/update_check.py", "import os, sys\nopen(os.path.join(os.environ['T'], 'asked'), 'w').write(' '.join(sys.argv[1:]))\n")
        self.put(here + "/work/update/status.txt", "state=available\ninstalled=v1\nlatest=v2.0\n")
        code, calls = self.run_it(answers=["0 update", "1"])
        self.assertEqual((code, calls), (0, ["update"]), self.said)
        self.assertIn("update Update to v2.0", self.windows("list")[0])
        self.assertEqual(self.get("asked"), "")
        self.put("home/.config/infamous-port/settings.ini", "PS3_UPDATE_CHECK=0\n")
        self.run_it(answers=["1"], XDG_CONFIG_HOME="")
        self.assertEqual(self.get("asked"), "--no-ask")

    def test_kdialog(self):
        for f, text in {"kdialog": KDIALOG, "qdbus6": QDBUS}.items():
            self.put("bin/" + f, text)
        os.remove(os.path.join(self.d, "bin", "zenity"))
        path = os.environ["PATH"]
        if shutil.which("zenity"):          # this PC has a real one, which would come first: all programs but that one
            path = os.path.join(self.d, "all")
            os.mkdir(path)
            for f in [e for d in os.environ["PATH"].split(os.pathsep) if os.path.isdir(d) for e in os.scandir(d)]:
                if f.name != "zenity" and not os.path.lexists(os.path.join(path, f.name)):
                    os.symlink(f.path, os.path.join(path, f.name))
        with mock.patch.dict(os.environ, PATH=path):
            code, calls = self.run_it(answers=["0", "0 file", "0 /g/a.pkg", "0 play"], setup=["71 No game was chosen.", "0"])
        self.assertEqual((code, calls), (0, [self.LOOK, self.BUILD + " --game=/g/a.pkg", "play "]), self.said)
        self.assertIn('org.kde.kdialog-7 /ProgressDialog Set  value 35\norg.kde.kdialog-7 /ProgressDialog setLabelText Half & <way>\n', self.get("bar"))
        self.assertIn(" *.iso *.ISO *.pkg *.PKG|Disc image or package ", self.get("windows"))

    def test_terminal(self):
        """no windows wanted: the same in a terminal, a dragged file has quotes"""
        code, calls = self.run_it(setup=["71 No game was chosen.", "0"], text="y\n'/g/a b.iso' \n1\n", PORT_NO_WINDOWS="1")
        self.assertEqual((code, calls), (0, [self.LOOK, self.BUILD + " --game=/g/a b.iso", "play "]), self.said)
        self.assertEqual(self.get("windows"), "")
        self.assertIn(" 35 %  Half & <way>", self.said)

    def test_words(self):
        """the line of Setup that says which copy it has found"""
        with open(os.path.join(TOOLS, "setup_linux.py"), encoding="utf-8") as f:
            self.assertIn('say(f"  found on this PC: {', f.read())


class Programs(unittest.TestCase):
    def test_compiled(self):
        """"Install inFAMOUS" and "Play inFAMOUS": programs for every Linux (build.py's check()), and different"""
        try:
            port_paths.get("llvm")
        except SystemExit:
            self.skipTest("no clang here")
        made = launcher.programs()
        self.assertEqual(sorted(made), ["Install inFAMOUS", "Play inFAMOUS"])
        self.assertEqual([b"--play" in made[n] for n in sorted(made)], [False, True])
        b = bytearray(made["Play inFAMOUS"])
        b[16] = 3                                       # PIE: GNOME would not start it
        self.assertRaises(ValueError, launcher.check, bytes(b))


@unittest.skipUnless(os.name == "nt", "for Windows")
class Shortcut(Case):
    def test_made(self):
        """shortcut.ps1, in a folder with letters of every kind: once more is the same one, another folder's stays"""
        read = self.put("read.ps1", b"\xef\xbb\xbf" + """param($d)
[Console]::OutputEncoding = [Text.Encoding]::UTF8
foreach ($i in (New-Object -ComObject Shell.Application).NameSpace($d).Items()) { $i.Name + "|" + $i.GetLink.Path + "|" + $i.GetLink.WorkingDirectory }""".encode())
        to, ps = os.path.join(self.d, "Schreibtisch [ع]"), ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File"]
        ports = [os.path.join(self.d, n) for n in ("Spiele ü [1] $x عربي", "another")]
        for p in ports:
            os.makedirs(os.path.join(p, "tools"))
            shutil.copy(os.path.join(TOOLS, "shortcut.ps1"), os.path.join(p, "tools"))
        script = [os.path.join(p, "tools", "shortcut.ps1") for p in ports]
        self.assertEqual(subprocess.run([*ps, script[0], "-To", to], capture_output=True).returncode, 1)        # nothing to start in there
        for p in ports:
            self.put(os.path.basename(p) + "/Play inFAMOUS.cmd")
        for s in script[0], script[0], script[1]:
            p = subprocess.run([*ps, s, "-To", to], capture_output=True)
            self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        said = subprocess.run([*ps, read, to], capture_output=True, encoding="utf-8-sig").stdout.splitlines()
        self.assertEqual(sorted(said), sorted(f"inFAMOUS (PC port){n}|{os.path.join(p, 'Play inFAMOUS.cmd')}|{p}" for n, p in zip(("", " 2"), ports)))


class Steam(Case):
    """a made-up Steam folder; Steam itself is never asked nor started"""
    def setUp(self):
        super().setUp()
        self.steam = os.path.join(self.d, "Steam")
        self.exe = self.put("port ü/tools/play.sh", "#!/bin/sh\n")
        self.runs, self.started = [], []
        for name, value in dict(ROOT=os.path.join(self.d, "port ü"), running=lambda: bool(self.runs and self.runs.pop(0)), steam=lambda root, *a: self.started.append(a)).items():
            p = mock.patch.object(steam, name, value)
            p.start()
            self.addCleanup(p.stop)
        sleep = mock.patch.object(steam.time, "sleep")
        sleep.start()
        self.addCleanup(sleep.stop)
        long = 76561197960265728
        self.put("Steam/config/loginusers.vdf", '"users"\n{\n' + "".join(f'\t"{long + i}"\n\t{{\n\t\t"AccountName"\t\t"{n}"\n\t\t"Timestamp"\t\t"{t}"\n\t}}\n'
                                                                          for i, n, t in ((11, "old one", 100), (22, "new", 200))) + "}\n")
        for i in ("0", "11", "22", "33"):
            os.makedirs(os.path.join(self.steam, "userdata", i, "config"))
        self.file = "Steam/userdata/22/config/shortcuts.vdf"

    @staticmethod
    def entry(n, name, exe):
        return b"\0%d\0\x02appid\0\1\2\3\4\1AppName\0%s\0\1exe\0%s\0\7Odd\0ABCDEFGH\3F\0abcd\0tags\0\x010\0x y\0\x08\x08" % (n, name.encode(), exe.encode())

    def raw(self):
        with open(os.path.join(self.steam, "userdata", "22", "config", "shortcuts.vdf"), "rb") as f:
            return f.read()

    def fails(self, code, **k):
        with self.assertRaises(steam.Stop) as e:
            steam.add(self.steam, exe=self.exe, **k)
        self.assertEqual(e.exception.code, code)
        return str(e.exception)

    def test_users(self):
        self.assertEqual(steam.users(self.steam)[:2], [("22", "new"), ("11", "old one")])
        self.assertEqual(steam.steam_folder(self.steam), os.path.realpath(self.steam))
        self.assertEqual(steam.steam_folder(self.d), "")

    def test_added(self):
        """nothing but added, for the account that was used last; the old list is kept as a copy; a second time it is there already"""
        old = b"\0shortcuts\0" + self.entry(0, "Another", '"/x/y"') + self.entry(4, "INFAMOUS (pc port)", '"/other/play.sh"') + b"\x08\x08"
        self.put(self.file, old)
        self.assertEqual(steam.add(self.steam, exe=self.exe), "inFAMOUS (PC port) 2")
        new = self.raw()
        self.assertTrue(new.startswith(old[:-2]) and new.endswith(b"\x08\x08\x08\x08"))
        game = steam.read_shortcuts(os.path.join(self.d, *self.file.split("/")))[2][-1]
        self.assertEqual((game[1], steam.field(game[2], b"exe"), steam.field(game[2], b"startdir")),
                         (b"5", f'"{self.exe}"', f'"{os.path.join(self.d, "port ü", "")}"'))
        folder = os.path.dirname(os.path.join(self.d, *self.file.split("/")))
        copies = [f for f in os.listdir(folder) if f.startswith("shortcuts.vdf.bak-")]
        self.assertEqual([self.get(self.file.replace("shortcuts.vdf", f)).encode() for f in copies], [old])
        self.assertIn('"inFAMOUS (PC port) 2"', self.fails(4))
        self.assertEqual((self.raw(), self.started), (new, []))

    def test_new_list(self):
        self.assertEqual(steam.add(self.steam, user="22", exe=self.exe), steam.NAME)
        self.assertEqual(steam.read_shortcuts(os.path.join(self.d, *self.file.split("/")))[2][0][1], b"0")
        if os.name != "nt":
            self.assertEqual(os.stat(os.path.join(self.d, *self.file.split("/"))).st_mode & 0o777, 0o755)
        self.fails(1, user="44")

    @unittest.skipIf(os.name == "nt", "Windows has no such marks")
    def test_marks(self):
        self.put(self.file, b"\0shortcuts\0\x08\x08")
        os.chmod(os.path.join(self.d, *self.file.split("/")), 0o744)
        os.chmod(self.exe, 0o644)
        steam.add(self.steam, exe=self.exe)
        self.assertEqual((os.stat(os.path.join(self.d, *self.file.split("/"))).st_mode & 0o777, os.stat(self.exe).st_mode & 0o777), (0o744, 0o755))

    def test_left_alone(self):
        for odd in (b"\0shortcuts\0\x08\x08more", b"\0shortcuts\0\x09a\0\x08\x08", b"\0other\0\x08\x08", b"\0shortcuts\0\1a"):
            self.put(self.file, odd)
            self.fails(1)
            self.assertEqual(self.raw(), odd)

    def test_steam_runs(self):
        """not written while it runs; closed when asked to, and started again"""
        self.runs = [True]
        self.fails(3)
        self.assertEqual((self.started, os.listdir(os.path.join(self.steam, "userdata", "22", "config"))), ([], []))
        self.runs = [True, True, False]
        steam.add(self.steam, exe=self.exe, close=True)
        self.assertEqual(self.started, [("-shutdown",), ()])
        os.remove(os.path.join(self.d, *self.file.split("/")))
        self.runs, self.started = [True] * 200, []
        self.fails(3, close=True)
        self.assertEqual((self.started, os.listdir(os.path.join(self.steam, "userdata", "22", "config"))), ([("-shutdown",)], []))

    def test_pictures(self):
        """from the player's copy, never over one that is there"""
        with mock.patch.object(steam.shutil, "which", return_value=None):
            for n in ("ICON0", "PIC1"):
                self.put(f"port ü/game/disc/PS3_GAME/{n}.PNG", n)
            grid = os.path.join(self.d, "grid")
            self.put("grid/7_hero.png", "mine")
            steam.pictures(os.path.join(steam.ROOT, "game", "disc", "PS3_GAME"), grid, 7)
        self.assertEqual((self.get("grid/7_hero.png"), self.get("grid/7_logo.png"), len(os.listdir(grid))), ("mine", "ICON0", 2))


if __name__ == "__main__":
    unittest.main()
