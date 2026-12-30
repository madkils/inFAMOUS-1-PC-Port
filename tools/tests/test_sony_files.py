"""tools/sony_files.py and tools/game_image.py with a server on this PC, made-up files and a stand-in for ps3tool. Nothing comes
from the internet, and no real ps3tool, system software or game is touched.
    python -I tools/tests/test_sony_files.py
"""
import contextlib
import hashlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
import zipfile
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.dirname(HERE), HERE]
import fetch_tools as ft  # noqa: E402
import game_image as gi  # noqa: E402
import made_up  # noqa: E402
import sony_files as sf  # noqa: E402
import test_fetch_tools as web  # noqa: E402

SFO = b"\0PSF" + b"\1\1\0\0" + (52).to_bytes(4, "little") + (68).to_bytes(4, "little") + (2).to_bytes(4, "little") \
    + b"\x00\x00\x04\x02" + (5).to_bytes(4, "little") * 2 + bytes(4) + b"\x06\x00\x04\x02" + (10).to_bytes(4, "little") * 2 + (5).to_bytes(4, "little") \
    + b"TITLE\0TITLE_ID\0\0" + b"Game\0" + b"BCUS98119\0"
GAME = {"PS3_DISC.SFB": b"disc", "PS3_GAME/PARAM.SFO": SFO, "PS3_GAME/USRDIR/EBOOT.BIN": b"SCE\0" + made_up.PROGRAM,
        "PS3_GAME/USRDIR/cache/psarc/install1/a.psarc_s": b"PSAR" + os.urandom(9000), "PS3_GAME/USRDIR/empty.txt": b"",
        "PS3_GAME/USRDIR/sounds/gr\u00f6\u00dfe \u0639.mp3": b"sound", "PS3_UPDATE/PS3UPDAT.PUP": b"not needed",
        **{f"PS3_GAME/USRDIR/many/a file with a rather long name {i:03}.bin": bytes([i]) for i in range(40)}}


class Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        web.Fetch.setUpClass.__func__(cls)

    @classmethod
    def tearDownClass(cls):
        web.Fetch.tearDownClass.__func__(cls)

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="sf [1] & \u0639 ")
        web.FILES.clear(), web.CUT.clear(), web.ASKED.clear()
        self.pup, self.fw = made_up.software([self.url + "/a/PS3UPDAT.PUP", self.url.replace("127.0.0.1", "localhost") + "/b/PS3UPDAT.PUP"])
        tool = made_up.PS3TOOL
        real = ft.download
        for p in (mock.patch.object(ft, "CACHE", self.p("cache")), mock.patch.object(ft, "DL", self.p("cache", "downloads")),
                  mock.patch.object(sf, "OWN", self.p("Sony files")), mock.patch.object(sf, "facts", lambda: self.fw),
                  mock.patch.object(sf, "PS3TOOL", dict(commit="c", blob=made_up.blob(tool), size=len(tool))),
                  mock.patch.object(sf, "PS3TOOL_URLS", (self.url + "/{commit}/1", self.url + "/{commit}/2")),
                  mock.patch.object(sf, "pycrypto", lambda: None), mock.patch.dict(os.environ, MADE_UP_TOOLS=os.path.dirname(HERE)),
                  mock.patch.object(ft, "download", lambda *a, **k: real(*a, **{"wait": 0, "tries": 2, **k})), mock.patch.object(ft.time, "sleep", lambda s: None),
                  contextlib.redirect_stdout(io.StringIO()) if "-v" not in sys.argv else contextlib.nullcontext()):
            p.__enter__()
            self.addCleanup(p.__exit__, None, None, None)
        self.addCleanup(shutil.rmtree, self.dir, ignore_errors=True)
        web.FILES["/c/1"] = tool

    def p(self, *n):
        return os.path.join(self.dir, *n)

    def put(self, name, b):
        os.makedirs(os.path.dirname(self.p(name)), exist_ok=True)
        with open(self.p(name), "wb") as f:
            f.write(b)
        return self.p(name)

    def read(self, *n):
        with open(self.p(*n), "rb") as f:
            return f.read()

    def tree(self, top):
        return {os.path.relpath(os.path.join(d, f), self.p(top)).replace("\\", "/"): self.read(d, f) for d, _, fs in os.walk(self.p(top)) for f in fs}


class Sony(Base):
    def modules(self):
        self.assertEqual(self.tree("fw"), {m + ".prx": b"\x7fELF" + m.encode() for m in made_up.MODULES})
        self.assertEqual(sorted(os.listdir(self.p("cache"))), ["downloads", "ps3tool.py"] if os.path.isdir(self.p("cache", "downloads")) else ["ps3tool.py"])

    def test_from_sony(self):
        web.FILES["/a/PS3UPDAT.PUP"], web.CUT["/a/PS3UPDAT.PUP"] = self.pup, 1
        sf.firmware(self.p("fw"))
        self.modules()
        self.assertEqual(os.listdir(self.p("cache", "downloads")), [])                # the big file is deleted again
        self.assertIn(("/a/PS3UPDAT.PUP", f"bytes={len(self.pup) // 2}-"), web.ASKED)  # and a cut download went on
        n = len(web.ASKED)
        sf.firmware(self.p("fw"))
        self.assertEqual(len(web.ASKED), n)                                            # nothing to do any more

    def test_second_server(self):
        """The second one is not 127.0.0.1 by name: plain http works for this file, and for no other."""
        web.FILES["/b/PS3UPDAT.PUP"] = self.pup
        sf.firmware(self.p("fw"))
        self.modules()
        with self.assertRaisesRegex(ft.Stop, "safe connection"):
            ft.download(self.fw["urls"][1], self.p("x"), "x", sha256=self.fw["sha256"])
        with self.assertRaisesRegex(ft.Stop, "no hash"):
            ft.download(self.fw["urls"][1], self.p("x"), "x", content="0" * 64, plain=True)

    def test_own_file(self):
        self.put("Sony files/PS3UPDAT.PUP", b"another one")
        own = self.put("Sony files/any name.bin", self.pup)
        sf.firmware(self.p("fw"))
        self.modules()
        self.assertEqual([a for a, _ in web.ASKED], ["/c/1"])
        self.assertTrue(os.path.isfile(own))

    def test_not_to_be_had(self):
        web.FILES["/a/PS3UPDAT.PUP"] = web.FILES["/b/PS3UPDAT.PUP"] = b"PUP but changed"
        with self.assertRaisesRegex(ft.Stop, "not used.*Sony files"):
            sf.firmware(self.p("fw"))
        self.assertFalse(os.path.exists(self.p("fw")))
        self.assertTrue(os.path.isdir(self.p("Sony files")))

    def test_module_that_is_not_known(self):
        self.put("Sony files/x", self.pup)
        self.fw["modules"]["libsre"] = "0" * 64
        with self.assertRaisesRegex(ft.Stop, "libsre.*not the module"):
            sf.firmware(self.p("fw"))
        self.assertFalse(os.path.exists(self.p("fw", "libsre.prx")))
        self.assertFalse(os.path.exists(self.p("cache", "firmware.unpack")))

    def test_ps3tool(self):
        web.FILES["/c/1"] = made_up.PS3TOOL.replace(b"made up", b"changed")            # the same size, another content
        with self.assertRaisesRegex(ft.Stop, "not the file this port knows"):
            sf.ps3tool()
        self.assertFalse(os.path.exists(self.p("cache", "ps3tool.py")))
        web.FILES["/c/2"] = made_up.PS3TOOL
        path = sf.ps3tool()
        self.assertEqual(self.read(path), made_up.PS3TOOL)
        self.put("cache/ps3tool.py", b"print('something else')")                       # changed later: replaced before it is run
        source = self.put("in", b"SCE\0" + made_up.PROGRAM)
        sf.decrypt(source, self.p("out"))
        self.assertEqual((self.read("out"), self.read(path)), (made_up.PROGRAM, made_up.PS3TOOL))

    def test_decrypt(self):
        for b, why in ((b"what", "made up: this is not encrypted"), (b"SCE\0no program", "gave no program")):
            with self.assertRaisesRegex(ft.Stop, why):
                sf.decrypt(self.put("in", b), self.p("out"))
            self.assertEqual(sorted(os.listdir(self.dir)), ["cache", "in"])

    def test_the_real_facts(self):
        """What is pinned is whole, and safe where it can be."""
        with open(os.path.join(os.path.dirname(HERE), "firmware.json")) as f:
            fw = json.load(f)
        self.assertEqual([len(h) for h in [fw["sha256"], *fw["modules"].values()]], [64] * 4)
        self.assertTrue(all(".ps3.update.playstation.net/" in u and u.endswith("/PS3UPDAT.PUP") for u in fw["urls"]))
        self.assertTrue(all(u.startswith("https://") for u in sf.PYCRYPTO["urls"]))
        self.assertEqual(len(sf.PYCRYPTO["sha256"]), 64)


class Crypto(Base):
    def test_only_for_setups_python(self):
        real = sf.pycrypto.__wrapped__ if hasattr(sf.pycrypto, "__wrapped__") else REAL_PYCRYPTO
        b = io.BytesIO()
        with zipfile.ZipFile(b, "w") as z:
            z.writestr("Crypto/__init__.py", ""), z.writestr("pycryptodome-4.3.0.dist-info/RECORD", "")
        web.FILES["/w.whl"] = b.getvalue()
        part = dict(sf.PYCRYPTO, sha256=hashlib.sha256(b.getvalue()).hexdigest(), size=len(b.getvalue()), urls=(self.url + "/w.whl",))
        site = self.p("cache", "python", "Lib", "site-packages")
        os.makedirs(site)
        with mock.patch.object(sf, "PYCRYPTO", part), mock.patch.object(sf.importlib.util, "find_spec", lambda n: None):
            real()                                                                    # this Python is not the one in tools-cache
            self.assertEqual((os.listdir(site), web.ASKED), ([], []))
            with mock.patch.object(sys, "executable", self.p("cache", "python", "python.exe")):
                with mock.patch.dict(part, sha256="0" * 64):
                    real()                                                            # not the known file: goes on without
                self.assertEqual(os.listdir(site), [])
                real()
        self.assertEqual(sorted(os.listdir(site)), ["Crypto", "pycryptodome-4.3.0.dist-info"])


REAL_PYCRYPTO = sf.pycrypto


class Image(Base):
    want = {k: v for k, v in GAME.items() if not k.startswith("PS3_UPDATE")}

    def test_plain(self):
        for k in (dict(), dict(pieces=3), dict(joliet=False)):
            with self.subTest(**k):
                iso = self.put("game.iso", made_up.make_iso(GAME, **k))
                about = gi.look(iso)
                self.assertEqual({n: about[n] for n in ("title_id", "title", "encrypted", "bytes")},
                                 dict(title_id="BCUS98119", title="Game", encrypted=False, bytes=sum(map(len, self.want.values()))))
                gi.unpack(iso, self.p("to"))
                got = self.tree("to")
                if k == dict(joliet=False):                    # (short of the names' case, and of letters that Latin-1 has not)
                    got, want = ({n.upper(): b for n, b in t.items() if "sound" not in n.lower()} for t in (got, self.want))
                    self.assertEqual(got, want)
                else:
                    self.assertEqual(got, self.want)
                shutil.rmtree(self.p("to"))

    def test_goes_on(self):
        iso = self.put("game.iso", made_up.make_iso(GAME))
        seen, real = [], gi.copy_out

        def stop(i, w, path, tell):
            seen.append(os.path.basename(path))
            if len(seen) == 4:
                raise KeyboardInterrupt
            real(i, w, path, tell)
        with mock.patch.object(gi, "copy_out", stop):
            with self.assertRaises(KeyboardInterrupt):
                gi.unpack(iso, self.p("to"))
            self.assertFalse(os.path.exists(self.p("to", "PS3_GAME", "PARAM.SFO")))
            gi.unpack(iso, self.p("to"))
        self.assertEqual(self.tree("to"), self.want)
        self.assertEqual((len(seen), seen[-1]), (len(self.want) + 1, "PARAM.SFO"))

    def test_damaged(self):
        with self.assertRaisesRegex(ft.Stop, "not a disc image"):
            gi.look(self.put("a.iso", b"x" * 100000))
        with self.assertRaisesRegex(ft.Stop, "no PS3 game"):
            gi.look(self.put("b.iso", made_up.make_iso({"VIDEO_TS/a": b"x"})))
        whole = made_up.make_iso(GAME)
        with self.assertRaisesRegex(ft.Stop, "not whole"):
            gi.unpack(self.put("c.iso", whole[:-3 * made_up.S]), self.p("to"))
        self.assertFalse(os.path.exists(self.p("to", "PS3_GAME", "PARAM.SFO")))

    def test_names_stay_inside(self):
        for bad in ("..", "../../x", "..\\x", "C:x", "a\0b", "x..", "NUL:"):
            iso = self.put("game.iso", made_up.make_iso({**GAME, "PS3_GAME/bad": b"x"}, names={"bad": bad}))
            with self.assertRaisesRegex(ft.Stop, "cannot be used"):
                gi.unpack(iso, self.p("to"))
            self.assertFalse(os.path.exists(self.p("to")))

    def locked(self, key, **k):
        return self.put("game.iso", made_up.make_iso({n: bytes(c ^ key for c in b) for n, b in GAME.items()}, **k))

    def run_locked(self, iso, key):
        """unpack_locked, with sony_files in this process: it is the one that knows the stand-in"""
        def run(cmd):
            i = cmd.index("iso")
            try:
                sf.run_ps3tool(["iso"] + cmd[i + 3:] + cmd[i + 1:i + 3], "decrypting", cmd[i + 2], 1)
            except ft.Stop as e:
                print(e)
                return mock.Mock(returncode=1)
            return mock.Mock(returncode=0)
        with mock.patch.object(gi.subprocess, "run", run):
            gi.unpack_locked(iso, self.p("to"), key)

    def test_encrypted(self):
        iso = self.locked(77)
        self.assertEqual(gi.look(iso), dict(title_id="", title="", encrypted=True, key="", bytes=os.path.getsize(iso)))
        with self.assertRaises(SystemExit):
            self.run_locked(iso, "")
        key = self.put("game.dkey", b"77")
        self.assertEqual(gi.look(iso)["key"], key)
        with self.assertRaisesRegex(ft.Stop, "not the one of this disc"):
            self.run_locked(iso, self.put("wrong.dkey", b"78"))
        self.assertFalse(os.path.exists(self.p("to")))
        self.put("to/PS3_GAME/USRDIR/EBOOT.BIN", b"half of it")
        self.run_locked(iso, key)
        self.assertEqual(self.tree("to"), self.want)
        self.assertFalse(os.path.exists(self.p("to.unpack")))
        os.remove(key)
        self.assertEqual(gi.look(self.locked(77, mark=b"Encrypted 3K BLD"))["key"], "inside")


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
