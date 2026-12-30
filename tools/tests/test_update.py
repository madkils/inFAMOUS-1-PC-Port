"""tools/update_check.py, tools/update_port.py and what tools/start_linux.py does with them, with made-up releases: a small server on 127.0.0.1
stands in for GitHub, folders in a temporary folder for the port, and a script that writes a few files for Setup. GitHub is not asked, no game is
started, and no file of the player is touched. It runs on Linux, and on Windows but for the last test.
    python -I tools/tests/test_update.py
"""
import hashlib
import http.server
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(HERE)
sys.path.insert(0, TOOLS)
import start_linux  # noqa: E402
import update_check  # noqa: E402
import update_port  # noqa: E402

COMMIT = "madkils/inFAMOUS-1-PC-Port " + "0" * 40
# stands in for tools/setup.sh: what it "builds" says of which version it is
BUILDER = r'''
import os, sys, time
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def put(name, text):
    os.makedirs(os.path.dirname(os.path.join(root, name)), exist_ok=True)
    open(os.path.join(root, name), "w").write(text)
version = open(os.path.join(root, "port-version.txt")).read().splitlines()
do = open(os.path.join(root, "tools", "do.txt")).read()
put("work/words.txt", " ".join(sys.argv[1:]))
print("progress 0 Looking at this PC and your game\nprogress 0.500 Compiling", flush=True)
put("work/setup.json", '{"stamp": "new", "sources": "kept"}')
if os.path.exists(os.path.join(root, "work/launcher-built-with.txt")):
    os.remove(os.path.join(root, "work/launcher-built-with.txt"))
put("work/port/build/libInfamousGame_v2.so", version[0])
if do == "hang":
    put("work/hangs.txt", "x")
    time.sleep(60)
if do == "fail":
    print("a line of the compiler\nprogress 0.500 Stopped: This step did not work", flush=True)
    sys.exit(79)
put("work/port/build/libInfamousGame.so", version[0])
put("work/launcher-built-with.txt", version[1])
print("progress 1 Ready to play", flush=True)
'''


class GitHub(http.server.BaseHTTPRequestHandler):
    code, answer, zip, cut, headers_too, asked, same, loads = 200, b"", b"", False, {}, 0, 0, 0

    def do_GET(self):
        me = GitHub
        if self.path == "/file.zip":
            me.loads += 1
            return self.send(200, me.zip, me.zip[:len(me.zip) // 2] if me.cut else me.zip)
        me.asked += 1
        tag = '"' + hashlib.sha1(me.answer).hexdigest() + '"'
        if self.path != "/repos/madkils/inFAMOUS-1-PC-Port/releases/latest":
            self.send(500)
        elif me.code != 200:
            self.send(me.code)
        elif self.headers.get("If-None-Match") == tag:
            me.same += 1
            self.send(304)
        else:
            self.send(200, me.answer, me.answer, {"ETag": tag})

    def send(self, code, body=b"", part=b"", more=None):
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        for k, v in {**GitHub.headers_too, **(more or {})}.items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(part)

    def log_message(self, *_):
        pass


def release(version, do="ok"):
    out = {}
    for n in ("update_check.py", "update_port.py", "start_linux.py"):
        with open(os.path.join(TOOLS, n), encoding="utf-8") as f:
            out["tools/" + n] = f.read()
    if os.name == "nt":                     # (its bash may be anything)
        was = out["tools/update_port.py"]
        out["tools/update_port.py"] = was.replace('["bash", p.at("tools", "setup.sh")', '[sys.executable, "-I", p.at("tools", "recomplauncher.py")')
        assert out["tools/update_port.py"] != was
    out.update({"tools/recomplauncher.py": BUILDER, "tools/setup.sh": '#!/bin/bash\nexec python3 -I "$(dirname "$0")/recomplauncher.py" "$@"\n', "tools/do.txt": do,
                "engine/CMakeLists.txt": "same", "engine/libs/same.c": "same", "engine/libs/other.c": "of " + version, f"engine/libs/only {version}.c": "x",
                "assets/lang/ar/menu.txt": "of " + version, "README.md": "of " + version, "setup.sh": "# of " + version,
                "port-version.txt": f"Release v{version} (inFAMOUS-port-v{version}-Linux-x64.zip)\n{COMMIT}\n"})
    return out


def publish(version, do="ok", also=None, sha="", name=""):
    """GitHub has this one now"""
    f = io.BytesIO()
    with zipfile.ZipFile(f, "w", zipfile.ZIP_DEFLATED) as z:
        for n, text in {**release(version, do), **(also or {})}.items():
            i = zipfile.ZipInfo(n)
            i.create_system, i.external_attr = 3, (0o100755 if n.endswith((".sh", "Play inFAMOUS")) else 0o100644) << 16
            z.writestr(i, text)
    g = GitHub
    g.zip, g.cut, g.code, g.headers_too, g.asked, g.same, g.loads = f.getvalue(), False, 200, {}, 0, 0, 0
    g.answer = json.dumps(dict(
        tag_name="v" + version, name="Version " + version, published_at="2027-01-02T03:04:05Z", body="## New\r\n* **Faster** [here](https://example.org)\r\n\r\n\r\n<b>x</b> \U0001F600",
        assets=[dict(name=name or f"inFAMOUS-port-v{version}-Linux-x64.zip", size=len(g.zip), digest="sha256:" + (sha or hashlib.sha256(g.zip).hexdigest()), browser_download_url=Case.url + "/file.zip")])).encode()


class Case(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), GitHub)
        Case.url = f"http://127.0.0.1:{cls.server.server_port}"
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()
        cls.addClassCleanup(cls.server.server_close)
        cls.addClassCleanup(cls.server.shutdown)

    def setUp(self):
        self.d = os.path.realpath(tempfile.mkdtemp(prefix="i1 [u] "))
        self.addCleanup(shutil.rmtree, self.d, True)
        env = {k: v for k, v in os.environ.items() if not k.startswith(("RECOMPLAUNCHER", "XDG_"))}
        env.update(PORT_SETUP_API=self.url, HOME=self.d, XDG_CONFIG_HOME=os.path.join(self.d, "config"), XDG_DATA_HOME=os.path.join(self.d, "data"), XDG_CACHE_HOME=os.path.join(self.d, "cache"))
        p = mock.patch.dict(os.environ, env, clear=True)
        p.start()
        self.addCleanup(p.stop)

    def put(self, name, text):
        p = os.path.join(self.d, *name.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(text)
        return p

    def port(self, name="port"):
        """A folder with version 0.1.0, built, and with files of the player's in it"""
        files = {**release("0.1.0"), "work/port/build/InfamousRecomp": "of 0.1.0", "work/port/build/libInfamousGame.so": "of 0.1.0", "work/port/build/libSDL3.so.0": "x", "work/setup.json": '{"stamp": "old", "sources": "kept"}',
                 "work/launcher-built-with.txt": "old", "game/disc/x.bin": "the game", "config.local.json": "{}", "engine/libs/my own.c": "mine", "assets/lang/xx/menu.txt": "mine", "my notes.txt": "mine"}
        for n, text in files.items():
            os.utime(self.put(f"{name}/{n}", text), (1.7e9, 1.7e9))
        self.put("config/infamous-port/settings.ini", "A=1")
        self.put("data/infamous-port/gamedata/dev_hdd0/home/00000001/savedata/BCUS98119-S0/STATE", "a save")
        self.root = os.path.join(self.d, *name.split("/"))
        return self.root

    def read(self, name):
        return update_port.read(os.path.join(self.root, *name.split("/")))

    def picture(self, leave=("work/update", "work/logs")):
        """Every file but the updates' own, with its text and time"""
        out = {}
        for d, _, names in os.walk(self.root):
            for n in names:
                p = os.path.join(d, n)
                rel = os.path.relpath(p, self.root).replace(os.sep, "/")
                if not rel.startswith(leave) and "__pycache__" not in rel:
                    out[rel] = (update_port.sha256(p), int(os.stat(p).st_mtime))
        return out

    def script(self, name, *more):
        return [sys.executable, "-I", os.path.join(self.root, *name.split("/")), *more]

    def update(self, *more, script="tools/update_port.py"):
        p = subprocess.run(self.script(script, *more), stdin=subprocess.DEVNULL, capture_output=True, encoding="utf-8", errors="replace")
        return p.returncode, p.stdout.splitlines(), p.stdout + p.stderr

    def hanging(self):
        p = subprocess.Popen(self.script("tools/update_port.py"), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=os.name != "nt")
        for _ in range(300):
            if os.path.exists(os.path.join(self.root, "work", "hangs.txt")):
                return p
            time.sleep(0.1)
        self.fail("the made-up build does not start")

    def kill(self, p):
        if os.name == "nt":
            subprocess.run(["taskkill", "/F", "/T", "/PID", str(p.pid)], capture_output=True)
        else:
            os.killpg(p.pid, 9)
        p.wait()
        os.remove(os.path.join(self.root, "work", "hangs.txt"))


class Check(Case):
    def status(self, *more):
        code, _, text = self.update(*more, script="tools/update_check.py")
        self.assertEqual(code, 0, text)
        s = {"notes": []}
        for line in self.read("work/update/status.txt").splitlines():
            k, v = line.split("=", 1)
            s["notes"].append(v) if k == "notes" else s.update({k: v})
        return s

    def test_versions(self):
        n = update_check.number
        for new, old in (("v0.10.0", "v0.9.1"), ("v0.2.1", "v0.2"), ("1.0", "v0.99.99.99")):
            self.assertGreater(n(new), n(old))
        self.assertEqual(n("v0.2"), n("0.2.0"))
        self.assertIsNone(n("nightly") or n("v1.2.3.4.5") or n(""))

    def test_answers(self):
        self.port()
        publish("0.2.0")
        self.assertEqual((self.status("--no-ask")["message"], GitHub.asked), ("GitHub has not been asked yet.", 0))
        s = self.status()
        self.assertEqual((s["state"], s["installed"], s["latest"], s["title"], s["published"], s["notes"]),
                         ("available", "v0.1.0", "v0.2.0", "Version 0.2.0", "2027-01-02", ["New", "- Faster here", "", "x"]))
        self.assertEqual((self.status()["state"], GitHub.asked), ("available", 1))                      # not again within 6 hours
        self.assertEqual((self.status("--force")["state"], GitHub.asked, GitHub.same), ("available", 2, 1))
        GitHub.code, GitHub.headers_too = 403, {"X-RateLimit-Reset": str(int(time.time()) + 1000)}
        s = self.status("--force")
        self.assertEqual((s["state"], s["message"]), ("available", "GitHub is limiting questions from this network right now."))
        GitHub.code = 404
        s = self.status("--force")
        self.assertEqual((s["state"], s["message"], "latest" in s), ("unknown", "No release on GitHub yet.", False))
        publish("0.1.0")
        self.assertEqual(self.status("--force")["state"], "current")
        publish("0.3.0", name="inFAMOUS-port-v0.3.0-Windows-x64.zip")
        self.assertEqual(self.status("--force")["message"], "The files of v0.3.0 are not there yet.")

    def test_offline(self):
        self.port()
        os.environ["PORT_SETUP_API"] = "http://127.0.0.1:1"
        s = self.status()
        self.assertEqual(s["state"], "error")
        self.assertRegex(s["message"], r"^GitHub could not be reached \(")

    def test_no_version(self):
        self.port()
        os.remove(os.path.join(self.root, "port-version.txt"))
        self.assertEqual(self.update(script="tools/update_check.py")[0], 0)
        self.assertFalse(os.path.exists(os.path.join(self.root, "work", "update")))

    def test_check_now(self):
        """The menu's button, while the game runs"""
        self.port()
        publish("0.2.0")
        with mock.patch.object(time, "sleep", lambda _, real=time.sleep: real(0.02)):
            threading.Thread(target=update_check.watch, args=(self.root, False), daemon=True).start()
            for want, ask in (("has not been asked", False), ("state=available", True)):
                if ask:
                    self.put("port/work/update/check-now", "check\n")
                until = time.time() + 10
                while want not in self.read("work/update/status.txt") and time.time() < until:
                    time.sleep(0.1)
                self.assertIn(want, self.read("work/update/status.txt"))
        self.assertFalse(os.path.exists(os.path.join(self.root, "work", "update", "check-now")))


class Update(Case):
    def test_twice(self):
        self.port("a & b 100% \u00c4 \u00f6\u00df \u0639\u0644\u064a")
        was = self.picture()
        publish("0.2.0", also={"Play inFAMOUS": "x"})
        code, said, text = self.update()
        self.assertEqual((code, said[-1]), (0, "progress 1.000 Ready to play: v0.2.0"), text)
        now = self.picture()
        self.assertEqual((update_check.port_version(self.root), self.read("engine/libs/other.c")), ("v0.2.0", "of 0.2.0"))
        self.assertIn("v0.2.0", self.read("work/port/build/libInfamousGame.so"))
        for f in ("engine/libs/same.c", "game/disc/x.bin", "config.local.json", "assets/lang/xx/menu.txt", "my notes.txt"):
            self.assertEqual(was[f], now[f], f)
        self.assertGreater(now["engine/libs/other.c"][1], 1.7e9 + 9)
        self.assertEqual(self.read("work/left-over/engine/libs/my own.c"), "mine")
        self.assertFalse([f for f in ("engine/libs/my own.c", "engine/libs/only 0.1.0.c") if f in now])
        self.assertEqual(self.read("work/words.txt").replace("--prepare ", ""), "--own-folders")
        far = [float(s.split()[1]) for s in said if s.startswith("progress ")]
        self.assertEqual(far, sorted(far))
        self.assertIn(0.575, far)
        with open(os.path.join(self.d, "config", "infamous-port", "settings.ini"), encoding="utf-8") as f:
            self.assertEqual(f.read(), "A=1")
        data = os.path.join(self.d, "data", "infamous-port")
        self.assertEqual((len(os.listdir(os.path.join(data, "saves-backup"))), os.listdir(os.path.join(data, "before-update"))), (1, ["settings.ini"]))
        self.assertEqual([n for n in os.listdir(os.path.join(self.root, "work", "update")) if n != "lock"], [])
        if os.name != "nt":
            self.assertTrue(os.access(os.path.join(self.root, "Play inFAMOUS"), os.X_OK) and os.access(os.path.join(self.root, "setup.sh"), os.X_OK))
        GitHub.loads = 0
        code, said, text = self.update()
        self.assertEqual((code, said[-1], GitHub.loads), (0, "progress 1.000 This is the newest version already: v0.2.0", 0), text)
        self.assertEqual(now, self.picture())

    def refused(self, code, why):
        got, said, text = self.update()
        self.assertEqual(got, code, text)
        self.assertRegex(said[-1], r"^progress [\d.]+ Stopped: .*" + why)
        self.assertEqual(self.was, self.picture(self.leave))
        self.assertFalse(os.path.exists(os.path.join(self.root, "work", "update", "before", "going.txt")))

    def test_broken(self):
        self.port()
        self.leave = ("work/update", "work/logs", "work/words", "work/setup")
        self.was = self.picture(self.leave)
        publish("0.2.0")
        GitHub.cut = True
        self.refused(74, "could not be downloaded")
        publish("0.2.0", sha="0" * 64)
        self.refused(74, "hash")
        publish("0.2.0", also={"../../../evil.txt": "x"})
        self.refused(74, "outside its folder")
        publish("0.2.0", also={"port-version.txt": "x"})
        self.refused(74, "not the version")
        GitHub.code = 404
        self.refused(74, "no release")
        code, _, text = self.update("--console")
        self.assertEqual((code, "progress" in text, "The update stopped: There is no release" in text), (74, False, True), text)
        publish("0.2.0", "fail")
        self.refused(79, r"This step did not work\. The version you had \(v0\.1\.0\) is back")
        self.assertEqual(self.read("work/setup.json"), '{"stamp": "", "sources": "kept"}')      # (what is translated is made again, Play builds nothing)
        os.makedirs(os.path.join(self.root, ".git"))
        self.refused(79, "git checkout")
        os.rmdir(os.path.join(self.root, ".git"))
        os.makedirs(os.path.join(self.root, "recompdata"))
        self.refused(79, "RecompLauncher")

    def test_cut_off(self):
        self.port()
        leave = ("work/update", "work/logs", "work/words", "work/setup", "work/hangs")
        was = self.picture(leave)
        publish("0.2.0", "hang")
        p = self.hanging()
        self.assertEqual(self.update()[0], 69)                                      # a second one beside the first
        self.kill(p)
        self.assertEqual(update_check.port_version(self.root), "v0.2.0")
        # as if the PC had gone off while the files were put in place: some are the old ones again, one is at neither place
        for f in ("engine/libs/other.c", "tools/do.txt"):
            os.replace(os.path.join(self.root, "work/update/before/files", f), os.path.join(self.root, f))
        for f in ("README.md", "engine/libs/only 0.2.0.c"):
            os.remove(os.path.join(self.root, f))
        code, _, text = self.update("--root", self.root, "--undo", script="work/update/before/update_port.py")
        self.assertEqual((code, self.picture(leave)), (0, was), text)
        # cut off in the build, and then built by hand: it is not taken back any more
        self.kill(self.hanging())
        self.put("port/work/launcher-built-with.txt", COMMIT + "\n")
        self.assertEqual(self.update("--root", self.root, "--undo", script="work/update/before/update_port.py")[0], 0)
        self.assertEqual((update_check.port_version(self.root), self.read("work/left-over/engine/libs/my own.c")), ("v0.2.0", "mine"))
        # and simply started again
        shutil.rmtree(self.root)
        self.port()
        self.kill(self.hanging())
        publish("0.2.0")
        code, _, text = self.update()
        self.assertEqual((code, update_check.port_version(self.root)), (0, "v0.2.0"), text)
        self.assertIn("v0.2.0", self.read("work/port/build/libInfamousGame.so"))

    def test_game_open(self):
        self.port()
        was = self.picture()
        publish("0.2.0")
        lock = update_port.hold(os.path.join(self.d, "data", "infamous-port", "running.lock"))
        with lock:
            code, _, text = self.update()
        self.assertEqual((code, self.picture()), (69, was), text)
        self.assertIn("The game is open", text)

    @unittest.skipIf(os.name == "nt", "Windows ends a program without a word")
    def test_stop(self):
        """The window's "Stop" (SIGTERM to all of it): the version from before is back when it has ended"""
        self.port()
        leave = ("work/update", "work/logs", "work/words", "work/setup", "work/hangs")
        was = self.picture(leave)
        publish("0.2.0", "hang")
        p = self.hanging()
        os.killpg(p.pid, 15)
        self.assertEqual((p.wait(20), self.picture(leave)), (79, was))


class Start(Case):
    def test_update_or_again(self):
        """Both have the same exit status on Linux"""
        logs = os.path.join(self.d, "logs")
        os.makedirs(logs)
        game = self.put("game.py", "import os, sys\nn = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'n')\nruns = os.path.getsize(n) if os.path.exists(n) else 0\nopen(n, 'a').write('x')\n"
                                   "print(['[restart] exit 0x52455354: x', '[update] exit 0x55504454: the launcher updates the port'][runs], file=sys.stderr)\nsys.exit(84)\n")
        with mock.patch("builtins.print"):
            self.assertEqual(start_linux.play([sys.executable, "-I", game], dict(os.environ), self.d, logs, False), start_linux.UPDATE)
        self.assertEqual(os.path.getsize(os.path.join(self.d, "n")), 2)

    def test_cut_off(self):
        self.port()
        publish("0.2.0", "hang")
        p = self.hanging()
        with mock.patch.object(start_linux, "ROOT", self.root), mock.patch.object(os, "execv") as again:
            with self.assertRaises(start_linux.Stop) as e:
                start_linux.take_back()
            self.assertEqual(e.exception.code, 69)
            self.kill(p)
            start_linux.take_back()
            self.assertEqual((again.call_count, update_check.port_version(self.root)), (1, "v0.1.0"))
            start_linux.take_back()
            self.assertEqual(again.call_count, 1)

    def test_switched_off(self):
        self.port()
        for ini, want in (("A=1\nPS3_UPDATE_CHECK=0\n", False), ("PS3_UPDATE_CHECK=1\n", True), ("", True)):
            settings = os.path.dirname(self.put("s/settings.ini", ini))
            check, done = mock.Mock(), threading.Event()
            check.watch.side_effect = lambda *_: done.set()
            with mock.patch.object(start_linux, "ROOT", self.root):
                start_linux.look_for_updates(check, settings)
            self.assertTrue(done.wait(5))
            check.watch.assert_called_once_with(self.root, want)

    def test_start_update(self):
        self.port()
        with mock.patch.object(start_linux, "ROOT", self.root), mock.patch.object(os, "execvp") as run, mock.patch("builtins.print"):
            start_linux.start_update()
            self.assertEqual(run.call_args[0][1][-2:], [os.path.join(self.root, "tools", "update_port.py"), "--console"])
            gui = self.put("port/tools/install_gui.sh", "")
            start_linux.start_update()
            self.assertEqual(run.call_args[0], ("bash", ["bash", gui, "--update"]))


if __name__ == "__main__":
    unittest.main()
