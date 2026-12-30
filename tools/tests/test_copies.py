"""tools/game_copy.py: which copies of the game Setup takes, with made-up ones, stand-ins for ps3tool and tools/edition.py and a server on this
PC. Nothing comes from the internet, and no real game, package or license is touched.
    python -I tools/tests/test_copies.py [-v]
"""
import json
import os
import sys
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [os.path.dirname(HERE), HERE]
import fetch_tools as ft  # noqa: E402
import game_copy as gc  # noqa: E402
import made_up as mu  # noqa: E402
import sony_files as sf  # noqa: E402
import test_fetch_tools as web  # noqa: E402
import test_sony_files  # noqa: E402

EU, US, STORE = "BCES00220", "BCUS98119", "NPUA80480"
CONTENT = f"UP9000-{STORE}_00-SOMETHING0000001"
UPDATE = f"EP9000-{EU}_00-SOMETHING0000002"
NEWER = mu.PROGRAM + b"newer"


def store(**k):
    return mu.copy(STORE, category="HG", **{"program": mu.store_program(CONTENT), **k})


def update(title_id=EU, version="01.02", content=UPDATE, program=NEWER, **more):
    """Its files, and the package"""
    files = {"PARAM.SFO": mu.sfo(TITLE_ID=title_id, TITLE="inFamous", CATEGORY="GD", APP_VER=version), "USRDIR/EBOOT.BIN": mu.store_program(content, program, 3), **more}
    return files, mu.package(files, content, update=True, free=True)


class Copies(test_sony_files.Base):
    def setUp(self):
        super().setUp()
        self.fw.pop("updates", None)
        for p in (mock.patch.object(gc, "ROOT", self.p("port")), mock.patch.object(gc, "HERE", self.p("port", "tools"))):
            p.start()
            self.addCleanup(p.stop)
        with open(os.path.join(os.path.dirname(os.path.dirname(HERE)), "titles", US + ".json"), encoding="utf-8") as f:
            self.us = json.load(f)
        self.put("port/titles/" + US + ".json", json.dumps(self.us).encode())
        self.put("port/tools/edition.py", mu.EDITION.encode())

    def folder(self, name, files, sub="PS3_GAME"):
        d = os.path.normpath(self.p(name))
        mu.put(files, os.path.join(d, sub))
        return d

    def no(self, words, code, do, *a, **k):
        with self.assertRaises(gc.No) as e:
            do(*a, **k)
        self.assertRegex(str(e.exception), words)
        self.assertEqual(e.exception.code, code, str(e.exception))
        self.assertNotIn("\n", str(e.exception))                # (Setup reads one line)

    def title(self):
        return json.loads(self.read("port", "work", "edition", "copy.json"))

    def known(self, package, files):
        """This update is the rule"""
        self.fw["updates"] = {EU: dict(version="01.02", file="update.pkg", bytes=len(package), sha256=ft.hashlib.sha256(package).hexdigest(),
                                       program=ft.hashlib.sha256(files["USRDIR/EBOOT.BIN"]).hexdigest(), urls=[self.url + "/u/update.pkg"])}

    # ---- which one it is

    def test_titles(self):
        for t in ("inFamous", "inFAMOUS\u2122", "INFAMOUS \u00ae", "inFAMOUS\uff5e\u60aa\u540d\u9ad8\u304d\u7537\uff5e", "\uff49\uff4e\uff26\uff21\uff2d\uff2f\uff35\uff33"):
            self.assertTrue(gc.is_this_game(t), t)
        for t in ("inFAMOUS 2", "inFAMOUS\u2122 2", "inFAMOUS Festival of Blood", "inFAMOUS Demo", "Game", ""):
            self.assertFalse(gc.is_this_game(t), t)
        for i, n in ((US, "US disc"), (EU, "European disc"), ("BCAS20074", "Asian disc"), (STORE, "US PlayStation Store copy"), ("XXXX00000", "disc")):
            self.assertEqual(gc.edition(i), n)

    def test_discs(self):
        """A disc nobody has named here is taken, whatever part of it was chosen"""
        for title_id in (EU, "BCAS20074", "BCJS99999"):
            d = self.folder(title_id, mu.copy(title_id))
            for chosen in (d, os.path.join(d, "PS3_GAME"), os.path.join(d, "PS3_GAME", "USRDIR")):
                a = gc.look(chosen)
                self.assertEqual((a["kind"], a["path"], a["title_id"], a["license"], a["encrypted"]), ("disc", d, title_id, "", False))
        self.assertIn("European disc 01.00 (BCES00220)", gc.look(self.p(EU))["name"])
        self.put("other/PS3_GAME/PARAM.SFO", mu.sfo(TITLE_ID="BCES00001", TITLE="Another Game"))
        self.assertEqual(gc.look(self.dir)["path"], self.p("BCAS20074"))        # (the folder above: the first that is the game)

    def test_not_the_game(self):
        for title in ("inFAMOUS 2", "Another Game"):
            self.no("first inFAMOUS", 72, gc.look, self.folder("x", mu.copy(title=title)))
        self.no("does not exist", 71, gc.look, self.p("nothing"))
        os.mkdir(self.p("empty"))
        self.no("no game in", 71, gc.look, self.p("empty"))
        self.put("images/a.ISO", b"x"), self.put("packages/a.pkg", b"x")
        self.no("choose the .iso file itself", 71, gc.look, self.p("images"))
        self.no("choose the .pkg file itself", 71, gc.look, self.p("packages"))
        self.no("not a disc image", 71, gc.look, self.p("images", "a.ISO"))
        self.no("is a save", 71, gc.look, self.folder("save", {"PARAM.SFO": mu.sfo(TITLE="inFAMOUS", CATEGORY="SD")}, ""))
        self.no("its folder is named PS3_GAME", 71, gc.look, self.folder("renamed", mu.copy(), ""))
        self.no("only an update", 71, gc.look, self.folder("hdd", update()[0], ""))

    def test_not_whole(self):
        f = mu.copy()
        big = "USRDIR/cache/psarc/install2/infamous2.psarc_s"
        self.no("not whole.* instead of", 72, gc.look, self.folder("cut", {**f, big: f[big][:-1]}))
        self.no("not whole", 72, gc.look, self.folder("cut early", {**f, big: f[big][:20]}))
        self.no("still encrypted", 72, gc.look, self.folder("locked", {**f, big: b"\1" * 99}))
        self.no("no archive in", 72, gc.look, self.folder("none", {n: b for n, b in f.items() if "psarc" not in n}))
        self.no("program is missing", 72, gc.look, self.folder("no program", {n: b for n, b in f.items() if "EBOOT" not in n}))
        self.no("infamous1.psarc_s", 72, gc.look, self.folder("half", {n: b for n, b in f.items() if "install1" not in n}))

    def test_an_american_disc_of_any_pressing(self):
        """Its archives have other sizes than those in titles/BCUS98119.json, which are of a European disc that only calls itself American"""
        for version in ("01.00", "02.00"):
            d = self.folder("us" + version, mu.copy(US, version=version))
            a = gc.look(d)
            self.assertEqual((a["title_id"], a["version"], a["name"]), (US, version, f"inFAMOUS, US disc {version} ({US})"))
            self.assertEqual(gc.program(os.path.join(d, "PS3_GAME"))["version"], version)
            self.assertEqual(self.title()["edition"], "US disc " + version)
            self.assertEqual({a["path"]: a["bytes"] for a in self.title()["archives"]},
                             {a["path"]: os.path.getsize(os.path.join(d, "PS3_GAME", "USRDIR", a["path"])) for a in self.us["archives"]})

    def test_images(self):
        files = {"PS3_GAME/" + n: b for n, b in mu.copy().items()}
        a = gc.look(self.put("a.iso", mu.make_iso(files)))
        self.assertEqual((a["kind"], a["title_id"], a["encrypted"], a["path"]), ("image", EU, False, self.p("a.iso")))
        b = bytearray(mu.make_iso(files))
        locked = {n: bytes(c ^ 77 for c in b) for n, b in files.items()}
        a = gc.look(self.put("b.iso", mu.make_iso(locked)))
        self.assertEqual((a["title_id"], a["encrypted"], a["key"]), ("", True, ""))
        files["PS3_GAME/PARAM.SFO"] = mu.sfo(TITLE_ID="BCES01143", TITLE="inFAMOUS 2")
        self.no("first inFAMOUS", 72, gc.look, self.put("c.iso", mu.make_iso(files)))
        self.assertEqual(len(b) % 2048, 0)

    def test_store(self):
        """As a PS3 or an RPCS3 has it, with the license beside it, in the RPCS3, given, or not there"""
        d = self.folder("rpcs3/dev_hdd0/game/" + STORE, store(), "")
        for chosen in (d, os.path.join(d, "USRDIR"), os.path.dirname(d)):
            a = gc.look(chosen)
            self.assertEqual((a["kind"], a["path"], a["license"], a["rap"]), ("store", d, CONTENT, ""))
        in_rpcs3 = os.path.normpath(self.put(f"rpcs3/dev_hdd0/home/00000001/exdata/{CONTENT}.rap", mu.license_file(CONTENT)))
        self.assertEqual(gc.look(d)["rap"], in_rpcs3)
        elsewhere = self.folder("elsewhere/x", store(), "")
        self.assertEqual(gc.look(elsewhere)["rap"], "")
        self.assertEqual(gc.look(elsewhere, hdds=[self.p("rpcs3", "dev_hdd0")])["rap"], in_rpcs3)
        self.put("elsewhere/another.rap", bytes(16)), self.put(f"elsewhere/{CONTENT}.rap", bytes(5))          # (another game's; a broken one)
        self.assertEqual(gc.look(elsewhere)["rap"], "")
        near = os.path.normpath(self.put("elsewhere/my " + STORE + ".rap", mu.license_file(CONTENT)))
        self.assertEqual(gc.look(elsewhere)["rap"], near)
        given = self.put("given.rap", mu.license_file(CONTENT))
        self.assertEqual(gc.look(elsewhere, given)["rap"], given)
        self.no("no license", 84, gc.look, elsewhere, self.put("x.dkey", b"77"))
        self.assertEqual(gc.look(self.folder("free", store(program=mu.store_program(CONTENT, kind=3)), ""))["license"], "")

    def test_packages(self):
        p = self.put("a.pkg", mu.package(store(), CONTENT))
        a = gc.look(p)
        self.assertEqual((a["kind"], a["title_id"], a["license"], a["rap"]), ("package", STORE, CONTENT, ""))
        self.put(CONTENT + ".rap", mu.license_file(CONTENT))
        self.assertTrue(gc.look(p)["rap"])
        self.no("not whole", 72, gc.look, self.put("cut.pkg", self.read("a.pkg")[:-1]))
        self.no("an update or an add-on", 71, gc.look, self.put("u.pkg", update()[1]))
        gc.take_package(p)
        self.assertEqual(mu.files_of(self.p("port", "game")), {"disc/PS3_GAME/" + n: b for n, b in store().items()})
        a = gc.look(self.p("port", "game", "disc"))
        self.assertEqual((a["kind"], a["license"]), ("disc", CONTENT))
        other = self.put("b.pkg", mu.package(mu.copy("NPUA80638", "inFAMOUS 2"), "UP9000-NPUA80638_00-X"))
        self.no("first inFAMOUS", 72, gc.take_package, other)
        self.assertEqual(sorted(os.listdir(self.p("port", "game"))), ["disc"])

    def test_find(self):
        eu, us = self.folder("games/eu", mu.copy()), self.folder("games/other", mu.copy(title="Another Game"))
        s = self.folder("rpcs3/dev_hdd0/game/" + STORE, store(), "")
        self.folder("rpcs3/dev_hdd0/game/NPUA00001", mu.copy("NPUA00001", "Another Game"), "")
        self.put("rpcs3/config/games.yml", f"{EU}: {eu}\nBCES00001: \"{us}/\"\nBCES00002: X:/gone/\n".replace("\\", "/").encode())
        self.assertEqual([a["path"] for a in gc.find([self.p("rpcs3")], [self.p("rpcs3", "dev_hdd0")])], [s, eu])

    # ---- its program

    def test_disc_without_an_update(self):
        d = self.folder("disc", mu.copy("BCAS20074", version="01.03"))
        out = gc.program(os.path.join(d, "PS3_GAME"))
        self.assertEqual((out["title_id"], out["version"]), ("BCAS20074", "01.03"))
        self.assertEqual(self.read("port", "eboot", "EBOOT.elf"), mu.PROGRAM)
        t = self.title()
        self.assertEqual((t["title_id"], t["edition"], t["eboot_elf_sha256"]), ("BCAS20074", "Asian disc 01.03", ft.hashlib.sha256(mu.PROGRAM).hexdigest()))
        self.assertEqual(t["saves"], dict(self.us["saves"], prefix="BCAS20074_INFAMOUS_", missions="BCAS20074_INF1_MISSION_"))
        self.assertEqual({a["path"]: a["bytes"] for a in t["archives"]}, {a["path"]: os.path.getsize(os.path.join(d, "PS3_GAME", "USRDIR", a["path"])) for a in self.us["archives"]})
        self.assertEqual(t["toc"], "0x1")                       # (edition.py's own answers stay)
        with mock.patch.object(sf, "decrypt", side_effect=AssertionError):
            gc.program(os.path.join(d, "PS3_GAME"))             # a second time there is nothing to decrypt
        self.assertFalse(os.path.exists(self.p("port", "game")))

    def test_program_that_does_not_work_yet(self):
        d = self.folder("disc", mu.copy())
        gc.program(os.path.join(d, "PS3_GAME"))
        was = self.read("port", "eboot", "EBOOT.elf")
        d = self.folder("disc2", mu.copy(program=b"SCE\0" + mu.PROGRAM + b"MADE-UP-UNKNOWN"))
        self.no(r"European disc 01\.00 \(BCES00220\).*not work with this one yet.*another one\..*Nothing was built.*issues.*report\.txt", 72, gc.program, os.path.join(d, "PS3_GAME"))
        self.assertEqual(self.read("port", "eboot", "EBOOT.elf"), was)
        with mock.patch.object(gc, "say") as say:                       # what did not fit is in Setup's log, not only in the file
            self.assertRaises(gc.No, gc.program, os.path.join(d, "PS3_GAME"))
        self.assertIn("log:   made up", [x[0][0] for x in say.call_args_list])
        for n in ("title.json", "copy.json"):
            self.assertFalse(os.path.exists(self.p("port", "work", "edition", n)))      # nothing to build from
        self.assertEqual(os.listdir(self.p("port", "eboot")), ["EBOOT.elf"])
        d = self.folder("disc4", mu.copy(program=b"SCE\0" + mu.PROGRAM + b"MADE-UP-UNKNOWN MADE-UP-SILENT"))
        self.no(r"another one\. Nothing was built.*with this message\.$", 72, gc.program, os.path.join(d, "PS3_GAME"))        # (no file is named that is not there)
        d = self.folder("disc3", mu.copy(program=b"SCE\0" + mu.PROGRAM + b"MADE-UP-FAULT"))
        with self.assertRaisesRegex(SystemExit, "a fault of the port"):
            gc.program(os.path.join(d, "PS3_GAME"))

    def test_store_program(self):
        d = self.folder("a/" + STORE, store(), "")
        self.no(f"only with your own license for it, the file {CONTENT}.rap", 84, gc.program, d)
        wrong = self.put(f"a/{CONTENT}.rap", bytes(16))
        self.no("does not open", 84, gc.program, d)
        self.put("rpcs3/dev_hdd0/home/00000001/exdata/" + CONTENT + ".rap", mu.license_file(CONTENT))
        gc.program(d, hdds=[self.p("rpcs3", "dev_hdd0")])       # the second one opens it
        self.assertEqual(self.read("port", "eboot", "EBOOT.elf"), mu.PROGRAM)
        self.assertEqual(self.title()["edition"], "US PlayStation Store copy 01.00")
        os.remove(self.p("port", "eboot", "EBOOT.elf")), os.remove(wrong)
        d2 = self.folder("b", store())                          # copied into the port: the license is looked for where the copy came from
        self.no("only with your own", 84, gc.program, os.path.join(d2, "PS3_GAME"), near=d)
        gc.program(os.path.join(d2, "PS3_GAME"), self.put("x.rap", mu.license_file(CONTENT)), near=d)

    # ---- updates

    def test_own_update(self):
        """Beside the copy, in "Sony files" or in an RPCS3; the newest, and nothing else's"""
        d = self.folder("g/disc", mu.copy("BCES00591"))
        game, content = os.path.join(d, "PS3_GAME"), "EP9000-BCES00591_00-X"
        self.put("g/no.pkg", update()[1])                       # (another disc's)
        self.put("g/broken.pkg", update("BCES00591", "01.09", content)[1][:200])
        self.assertEqual(gc.program(game)["version"], "01.00")
        self.put("g/renamed.pkg", update("BCES00591", "01.01", content, **{"USRDIR/more.txt": b"more"})[1])
        self.assertEqual(gc.program(game)["version"], "01.01")
        mine = self.p("port", "game", "dev_hdd0", "game", "BCES00591")
        self.assertEqual(set(mu.files_of(mine)), {"PARAM.SFO", "USRDIR/EBOOT.BIN", "USRDIR/more.txt"})
        self.assertEqual(self.read("port", "eboot", "EBOOT.elf"), NEWER)
        self.folder("rpcs3/dev_hdd0/game/BCES00591", {**update("BCES00591", "01.02", program=NEWER + b"!")[0], "USRDIR/installed.bin": b"x" * 99}, "")
        self.assertEqual(gc.program(game, hdds=[self.p("rpcs3", "dev_hdd0")])["version"], "01.02")
        self.assertNotIn("USRDIR/installed.bin", mu.files_of(mine))
        self.put(f"Sony files/{content}-A0103-V0100-PE.pkg", update("BCES00591", "01.03", content)[1])
        self.assertEqual(gc.program(game)["version"], "01.03")
        for p in ("g/renamed.pkg", "g/broken.pkg"):
            os.remove(self.p(*p.split("/")))
        self.assertEqual(gc.program(game)["version"], "01.03")  # what the port has stays

    def test_the_us_disc_takes_none(self):
        d = self.folder("g/disc", mu.copy(US))
        self.put("g/u.pkg", update(US)[1])
        self.assertEqual(gc.program(os.path.join(d, "PS3_GAME"))["version"], "01.00")

    def test_update_that_is_the_rule(self):
        files, package = update()
        self.known(package, files)
        web.FILES["/u/update.pkg"] = package
        d = self.folder("g/disc", mu.copy())
        game = os.path.join(d, "PS3_GAME")
        self.assertEqual(gc.program(game)["version"], "01.02")
        self.assertEqual(self.read("port", "eboot", "EBOOT.elf"), NEWER)
        self.assertEqual([p for p, _ in web.ASKED], ["/u/update.pkg", "/c/1"])  # (that one is ps3tool)
        self.assertEqual(os.listdir(self.p("cache", "downloads")), [])
        web.ASKED.clear()
        gc.program(game)
        self.assertEqual(web.ASKED, [])                         # it is there
        # the player's own, under any name, or an RPCS3's: nothing is asked for
        for put in (lambda: self.put("g/x.pkg", package), lambda: self.put("Sony files/y.pkg", package)):
            ft.remove_tree(self.p("port", "game")), ft.remove_tree(self.p("port", "eboot"))
            p = put()
            self.assertEqual((gc.program(game)["version"], web.ASKED), ("01.02", []))
            os.remove(p)
        ft.remove_tree(self.p("port", "game"))
        self.folder("rpcs3/dev_hdd0/game/" + EU, files, "")
        self.assertEqual((gc.program(game, hdds=[self.p("rpcs3", "dev_hdd0")])["version"], web.ASKED), ("01.02", []))

    def test_update_that_cannot_be_had(self):
        files, package = update()
        self.known(package, files)
        d = self.folder("g/disc", mu.copy())
        self.put("g/old.pkg", update(version="01.01")[1])       # another update, and an RPCS3 with a changed program: neither is the known one
        self.folder("rpcs3/dev_hdd0/game/" + EU, update(program=NEWER + b"changed")[0], "")
        words = "needs Sony's update 01.02, and it could not be had.*download it yourself.*/u/update.pkg .*Sony files"
        self.no(words, 74, gc.program, os.path.join(d, "PS3_GAME"), hdds=[self.p("rpcs3", "dev_hdd0")])
        web.FILES["/u/update.pkg"] = package[:-1] + b"?"
        self.no(words, 74, gc.program, os.path.join(d, "PS3_GAME"))
        self.assertFalse(os.path.exists(self.p("port", "eboot", "EBOOT.elf")) or os.path.exists(self.p("port", "game")))


class Facts(unittest.TestCase):
    def test_the_real_update(self):
        for title_id, u in sf.facts()["updates"].items():
            self.assertRegex(title_id, r"^[A-Z]{4}\d{5}$")
            self.assertRegex(u["sha256"] + u["program"], "^[0-9a-f]{128}$")
            self.assertGreater(u["bytes"], 1 << 20)
            for url in u["urls"]:
                self.assertRegex(url, r"^http://[a-z0-9.]+\.playstation\.net/")
                self.assertTrue(url.endswith("/" + u["file"]) and title_id in u["file"])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]] + [a for a in sys.argv[1:] if a != "-v"])
