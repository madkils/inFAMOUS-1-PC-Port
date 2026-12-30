"""tools/fetch_tools.py with a server on this PC and made-up files: nothing that has not the known hash is used, a download
that was cut off goes on, an archive cannot write outside its folder. Nothing comes from the internet.
    python -I tools/tests/test_fetch_tools.py
"""
import contextlib
import hashlib
import http.server
import io
import os
import shutil
import sys
import tarfile
import tempfile
import threading
import unittest
import zipfile

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import fetch_tools as ft  # noqa: E402

FILES, CUT, ASKED = {}, {}, []      # path -> bytes; path -> how many times the connection breaks half-way; (path, Range)


class Server(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_GET(self):
        body, rng = FILES.get(self.path), self.headers.get("Range")
        ASKED.append((self.path, rng))
        if body is None:
            return self.send_error(404)
        start = int(rng[6:].rstrip("-")) if rng else 0
        self.send_response(206 if rng else 200)
        self.send_header("Content-Length", str(len(body) - start))
        self.end_headers()
        part = body[start:]
        if CUT.get(self.path):
            CUT[self.path] -= 1
            part = part[:len(part) // 2]
        self.wfile.write(part)


def sha(b):
    return hashlib.sha256(b).hexdigest()


def make_zip(files):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w") as z:
        for n, c in files.items():
            z.writestr(n, c)
    return b.getvalue()


class Fetch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Server)
        threading.Thread(target=cls.srv.serve_forever, daemon=True).start()
        cls.url = f"http://127.0.0.1:{cls.srv.server_port}"

    @classmethod
    def tearDownClass(cls):
        cls.srv.shutdown()
        cls.srv.server_close()

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="ft [1] & \u0639 ")
        FILES.clear(), CUT.clear(), ASKED.clear()
        self.quiet = contextlib.redirect_stdout(io.StringIO())
        self.quiet.__enter__()

    def tearDown(self):
        self.quiet.__exit__(None, None, None)
        shutil.rmtree(self.dir, ignore_errors=True)

    def p(self, *n):
        return os.path.join(self.dir, *n)

    def get(self, name, **k):
        ft.download(self.url + "/" + name, self.p(name), name, wait=0, **k)

    def test_right_hash(self):
        FILES["/a"] = b"x" * 3000000
        self.get("a", sha256=sha(FILES["/a"]))
        self.assertEqual(os.path.getsize(self.p("a")), 3000000)
        self.get("a", sha256=sha(FILES["/a"]))
        self.assertEqual(len(ASKED), 1)                     # there already

    def test_wrong_hash(self):
        FILES["/a"] = b"something else"
        with self.assertRaisesRegex(ft.Stop, "not used"):
            self.get("a", sha256=sha(b"right"))
        self.assertEqual(os.listdir(self.dir), [])

    def test_no_hash(self):
        with self.assertRaisesRegex(ft.Stop, "no hash"):
            self.get("a")
        self.assertEqual(ASKED, [])

    def test_goes_on(self):
        FILES["/a"], CUT["/a"] = os.urandom(5000000), 2
        self.get("a", sha256=sha(FILES["/a"]), size=5000000)
        with open(self.p("a"), "rb") as f:
            self.assertEqual(f.read(), FILES["/a"])
        self.assertEqual([r for _, r in ASKED], [None, "bytes=2500000-", "bytes=3750000-"])

    def test_not_there(self):
        with self.assertRaisesRegex(ft.Stop, "could not be downloaded"):
            self.get("gone", sha256=sha(b""), tries=2)

    def test_source_archive(self):
        """GitHub may pack the same files in another way, but not other files."""
        files = {"top/a.txt": b"one\ntwo\n", "top/b/c.c": b"int x;\n"}
        FILES["/s.zip"] = make_zip(files)
        with open(self.p("k.zip"), "wb") as f:
            f.write(make_zip({"other/b/c.c": b"int x;\n", "other/a.txt": b"one\r\ntwo\r\n"}))
        known = ft.content_hash(self.p("k.zip"))
        self.get("s.zip", content=known)
        FILES["/s.zip"] = make_zip({**files, "top/b/c.c": b"int y;\n"})
        os.remove(self.p("s.zip"))
        with self.assertRaisesRegex(ft.Stop, "not used"):
            self.get("s.zip", content=known)
        FILES["/s.zip"] = make_zip({**files, "top/new.c": b""})
        with self.assertRaisesRegex(ft.Stop, "not used"):
            self.get("s.zip", content=known)
        FILES["/s.zip"] = b"no archive"
        with self.assertRaisesRegex(ft.Stop, "not used"):
            self.get("s.zip", content=known)

    def test_unzip_stays_inside(self):
        for bad in ("../out.txt", "a/../../out.txt", "C:/out.txt"):
            with open(self.p("z.zip"), "wb") as f:
                f.write(make_zip({"good.txt": b"1", bad: b"2"}))
            with self.assertRaisesRegex(ft.Stop, "outside"):
                ft.unzip(self.p("z.zip"), self.p("to"))
            self.assertFalse(os.path.exists(self.p("to", "good.txt")))

    def test_part(self):
        """Download, check, unpack, and say so last: a .zip with a top folder, and a .tar.xz of which only a part is kept."""
        body = make_zip({"top-1/bin/x.exe": b"x", "top-1/r.txt": b"r"})
        t = io.BytesIO()
        with tarfile.open(fileobj=t, mode="w:xz") as tar:
            for n in ("big/bin/a.exe", "big/bin/other.exe", "big/lib/clang/22/h.h"):
                i = tarfile.TarInfo(n)
                i.size = 3
                tar.addfile(i, io.BytesIO(b"abc"))
        FILES["/x.zip"], FILES["/y.tar.xz"] = body, t.getvalue()
        old, ft.DL = ft.DL, self.p("dl")
        try:
            a = dict(label="X 1", size=len(body), to=self.p("x"), top="top-1", url=self.url + "/x.zip", sha256=sha(body))
            b = dict(label="Y 2", size=0, to=self.p("y"), top="big", url=self.url + "/y.tar.xz", sha256=sha(FILES["/y.tar.xz"]), keep=["bin/a.exe", "lib/clang"])
            for p in (a, b):
                self.assertFalse(ft.is_ready(p))
                ft.get_part(p)
                self.assertTrue(ft.is_ready(p))
            self.assertTrue(os.path.isfile(self.p("x", "bin", "x.exe")))
            self.assertEqual(sorted(os.listdir(self.p("y", "bin"))), ["a.exe"])
            self.assertTrue(os.path.isfile(self.p("y", "lib", "clang", "22", "h.h")))
            with self.assertRaisesRegex(ft.Stop, "did not come out"):
                ft.get_part(dict(b, to=self.p("z"), keep=["bin/a.exe", "bin/gone.exe"]))
        finally:
            ft.DL = old

    def test_upscalers(self):
        """Whole or not at all, known by their sizes afterwards; a server without them does not stop a Setup."""
        FILES["/LICENSE.txt"], FILES["/lib/x64/a.dll"] = b"terms\n", b"d" * 100
        files = [dict(path=n, to=t, size=len(FILES["/" + n]), sha256=sha(FILES["/" + n])) for n, t in (("LICENSE.txt", "LICENSE.txt"), ("lib/x64/a.dll", "lib/win/a.dll"))]
        p = dict(label="Up 1", folder="up", url=self.url + "/", files=files)
        deps, cfg, all_ = ft.DEPS, ft.port_paths._config, ft.upscalers
        ft.DEPS, ft.port_paths._config, ft.upscalers = self.p("deps"), lambda: {}, lambda: {"up": p}
        try:
            self.assertEqual(ft.missing_upscalers(), ["up"])
            body = FILES.pop("/lib/x64/a.dll")
            FILES["/lib/x64/a.dll"] = b"e" * 100
            ft.get_upscaler(p)
            self.assertEqual(ft.missing_upscalers(), ["up"])
            FILES["/lib/x64/a.dll"] = body
            ft.get_upscaler(p)
            self.assertEqual(ft.missing_upscalers(), [])
            with open(self.p("deps", "up", "lib", "win", "a.dll"), "rb") as f:
                self.assertEqual(f.read(), body)
        finally:
            ft.DEPS, ft.port_paths._config, ft.upscalers = deps, cfg, all_

    def test_upscaler_list(self):
        for k, p in ft.upscalers().items():
            self.assertRegex(p["url"], r"^https://raw\.githubusercontent\.com/.+/[0-9a-f]{40}/$", k)
            self.assertTrue(any("license" in i["to"].lower() for i in p["files"]), k)
            for i in p["files"]:
                self.assertRegex(i["sha256"], "^[0-9a-f]{64}$")
                self.assertNotRegex(i["to"], r"(^|/)\.\.(/|$)|^/|:|\\\\")

    def test_every_part_has_a_hash(self):
        for k, p in ft.PARTS.items():
            self.assertEqual(len(p.get("sha256") or p.get("content")), 64, k)
            self.assertTrue(p["url"].startswith("https://"), k)

    def test_microsoft(self):
        for bad in ("http://download.visualstudio.microsoft.com/x", "https://microsoft.com.example.org/x", "https://notmicrosoft.com/x", "file:///c:/x"):
            with self.assertRaisesRegex(ft.Stop, "not Microsoft's"):
                ft.from_microsoft(bad)
        for good in (ft.CHANNEL, "https://download.visualstudio.microsoft.com/x"):
            self.assertEqual(ft.from_microsoft(good), good)
        self.assertEqual(ft.base_name({"fileName": "Installers\\..\\..\\x.msi"}), "x.msi")

    @unittest.skipUnless(os.name == "nt", "Windows only")
    def test_signature(self):
        good = os.path.join(os.environ["SystemRoot"], "System32", "msiexec.exe")
        self.assertTrue(ft.signed_by_microsoft(good))
        self.assertFalse(ft.signed_by_microsoft(sys.executable))      # signed by somebody else, or not at all
        with open(good, "rb") as f:
            body = bytearray(f.read())
        body[len(body) // 2] ^= 1
        with open(self.p("changed.exe"), "wb") as f:
            f.write(body)
        self.assertFalse(ft.signed_by_microsoft(self.p("changed.exe")))

    def test_plan(self):
        """Microsoft's list, made up: the wanted versions, the right packages, the installers by name"""
        def pl(n):
            return {"fileName": n, "url": "https://download.visualstudio.microsoft.com/" + n, "sha256": "0" * 64, "size": 1}
        vc = "Microsoft.VC.14.38.17.8"
        pk = [{"id": f"{vc}.{n}", "payloads": [pl(n + ".vsix")]} for n in
              ("CRT.Headers.base", "CRT.x64.Desktop.base", "CRT.x64.Store.base", "Tools.HostX64.TargetX64.base")]
        pk += [{"id": "Microsoft.VC.14.44.17.14.Tools.HostX64.TargetX64.base", "payloads": [pl("new.vsix")]},
               {"id": "Microsoft.VisualStudio.Component.Windows11SDK.22621", "dependencies": {"Win11SDK_10.0.22621": "1"}},
               {"id": "Win11SDK_10.0.22621", "payloads": [pl("Installers\\Windows SDK Desktop Libs x64-x86_en-us.msi"), pl("Installers\\0.cab"), pl("Installers\\Other.msi")]}]
        channel = {"channelItems": [{"id": "Microsoft.VisualStudio.Manifests.VisualStudio", "payloads": [{"url": "list"}]}]}
        files, pay, full, sv = ft.plan_msvc(lambda u: channel if u == ft.CHANNEL else {"packages": pk})
        self.assertEqual((full, sv), ("14.38.17.8", "22621"))
        self.assertEqual([k for _, k in files], ["vsix"] * 4 + ["msi"])
        self.assertIn("0.cab", pay)

    def test_cab_names(self):
        n = b"0123456789abcdef0123456789abcdef.cab"
        with open(self.p("m.msi"), "wb") as f:
            f.write(b"..\\..\\" + b"x" * 40 + b"/.cab" + b"\0" * 40 + n + b"\0")
        self.assertEqual(list(ft.msi_cabs(self.p("m.msi"))), [n.decode()])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
