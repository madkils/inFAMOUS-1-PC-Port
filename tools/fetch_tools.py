"""Download what building the port needs: portable, so nothing is installed and no administrator is asked.

  tools-cache/cmake   CMake 3.31.3                 github.com/Kitware/CMake             47 MB
  tools-cache/ninja   Ninja 1.11.1                 github.com/ninja-build/ninja        0.3 MB
  tools-cache/llvm    LLVM 22.1.8 (clang-cl, lld)  github.com/llvm/llvm-project        862 MB
  tools-cache/msvc    the C++ headers and libraries of MSVC 14.38 } Microsoft's own packages, about 400 MB together. A Visual
  tools-cache/sdk     the Windows SDK 10.0.22621                  } Studio on the PC is not used: every version is different
  deps/               SDL3 3.4.22, the Vulkan headers 1.3.296, the sources of glslang 15.1.0 (tools/build_deps.py builds them)
  deps/dlss, deps/fidelityfx-sdk-2.4.0   NVIDIA's DLSS and AMD's FSR 3.1 (61 and 35 MB), only with --upscalers: they are under their
                      makers' own terms (tools/upscalers.json has the addresses, the licenses and each file's SHA-256)
  (tools-cache/python comes first: tools/fetch_tools.ps1 gets it, then runs this.)

The parts of Microsoft are under the Visual Studio Build Tools license (https://go.microsoft.com/fwlink/?LinkId=2179911) and
fetched only with --accept-msvc-license. The way follows Martins Mozeiko's portable-msvc.py (public domain,
https://gist.github.com/mmozeiko/7f3162ec2988e81e56d5c4e22cde9977).

Nothing is unpacked, compiled or started before its check:
  - a release file has its SHA-256 below;
  - GitHub makes the source archives of a tag anew, so their bytes may change: the SHA-256 below is over what is in them;
  - Microsoft's packages have the SHA-256 of Microsoft's own list, which comes from Microsoft's servers by HTTPS; their
    installers, and the one program of theirs that the build starts (rc.exe), must also carry Microsoft's valid signature.

A tool set on purpose for this PC (environment or config.local.json, tools/port_paths.py) is not downloaded. A download that
was cut off goes on where it stopped.

    python -I tools/fetch_tools.py [--accept-msvc-license] [--upscalers [dlss|fidelityfx]] [--list]
"""
import argparse
import glob
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import port_paths   # noqa: E402

for _f in sys.stdout, sys.stderr:       # (-I leaves out PYTHONUTF8, and a folder can have any name)
    if hasattr(_f, "reconfigure"):
        _f.reconfigure(encoding="utf-8", errors="replace")

# The real path: Windows Installer does not go through a junction or a substituted drive
CACHE = os.path.realpath(port_paths.CACHE)
DEPS = os.path.realpath(os.path.join(port_paths.ROOT, "deps"))
DL = os.path.join(CACHE, "downloads")
MSVC_LICENSE = "https://go.microsoft.com/fwlink/?LinkId=2179911"
CHANNEL = "https://aka.ms/vs/17/release/channel"       # Visual Studio 2022
MSVC_VERSION, SDK_VERSION = "14.38", "22621"
MICROSOFT = (".microsoft.com", ".visualstudio.com", ".aka.ms")
GH = "https://github.com/"
AGENT = {"User-Agent": "port-setup"}

# to: the folder; top: the archive's own top folder; sha256: of the file; content: of what is in it (content_hash); keep: only these
PARTS = {
    "cmake": dict(label="CMake 3.31.3", size=46570817, to=os.path.join(CACHE, "cmake"), top="cmake-3.31.3-windows-x86_64",
                  url=GH + "Kitware/CMake/releases/download/v3.31.3/cmake-3.31.3-windows-x86_64.zip",
                  sha256="d41e863589a3c152b1d14ecac2ffd1926f29aba64528984fcda8fd2b630f44ff"),
    "ninja": dict(label="Ninja 1.11.1", size=285922, to=os.path.join(CACHE, "ninja"), top="",
                  url=GH + "ninja-build/ninja/releases/download/v1.11.1/ninja-win.zip",
                  sha256="524b344a1a9a55005eaf868d991e090ab8ce07fa109f1820d40e74642e289abc"),
    "llvm": dict(label="LLVM 22.1.8", size=862053924, to=os.path.join(CACHE, "llvm"), top="clang+llvm-22.1.8-x86_64-pc-windows-msvc",
                 url=GH + "llvm/llvm-project/releases/download/llvmorg-22.1.8/clang%2Bllvm-22.1.8-x86_64-pc-windows-msvc.tar.xz",
                 sha256="d96c2cc1736f4eb7fa43cb9bbdf56d93551a9ae0a9aadb9c99c3c3b2b712a234",
                 # the whole archive is more than 5 GB unpacked
                 keep=["bin/" + n + ".exe" for n in ("clang-cl", "lld-link", "llvm-lib", "llvm-ar", "llvm-ranlib", "llvm-mt",
                                                     "llvm-rc", "clang-scan-deps", "llvm-profdata")] + ["lib/clang"]),
    "sdl3": dict(label="SDL3 3.4.22", size=0, to=os.path.join(DEPS, "SDL3-3.4.22"), top="SDL3-3.4.22",
                 url=GH + "libsdl-org/SDL/releases/download/release-3.4.22/SDL3-devel-3.4.22-VC.zip",
                 sha256="8e2abf2c6a0d91593b1cc9af6da5368f916da7fc8defae1bb1921247ba30954b"),
    "vulkan": dict(label="Vulkan headers 1.3.296", size=0, to=os.path.join(DEPS, "Vulkan-Headers"), top="Vulkan-Headers-1.3.296",
                   url="https://codeload.github.com/KhronosGroup/Vulkan-Headers/zip/refs/tags/v1.3.296", name="vulkan-headers.zip",
                   content="c71a09c67cf1fdd88b7846a647b6a55bcbe785767344fe8f17227f93185de8a5"),
    "glslang": dict(label="glslang 15.1.0", size=0, to=os.path.join(DEPS, "glslang-src"), top="glslang-15.1.0",
                    url="https://codeload.github.com/KhronosGroup/glslang/zip/refs/tags/15.1.0", name="glslang.zip",
                    content="e586c2413f1236c170aad68b9d9ac594358dc13382d66eb47d89562a63418044"),
}


class Stop(SystemExit):
    """What went wrong, in words for the player."""


def say(text):
    print("  " + text, flush=True)


def mb(n):
    return f"{n / 1048576:.0f} MB"


def file_hash(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def content_hash(path):
    """SHA-256 over every file's name and content in a .zip, without the top folder; line ends count the same either way."""
    h = hashlib.sha256()
    with zipfile.ZipFile(path) as z:
        for i in sorted(z.infolist(), key=lambda i: i.filename):
            if not i.is_dir():
                body = hashlib.sha256(z.read(i).replace(b"\r\n", b"\n")).hexdigest()
                h.update(f"{i.filename.split('/', 1)[-1]} {body}\n".encode())
    return h.hexdigest()


def retry_os(fn, *args):
    """A virus scanner holds a new file for a moment, and Windows then says "access denied" (5) or "in use" (32): up to 30 s."""
    for i in range(61):
        try:
            return fn(*args)
        except OSError as e:
            if i == 60 or getattr(e, "winerror", None) not in (5, 32):
                raise
            time.sleep(0.5)


def remove_tree(path):
    if os.path.isdir(path):
        retry_os(shutil.rmtree, path)


def fresh(path):
    remove_tree(path)
    os.makedirs(path)


_asked = set()


def windows_visits(url):
    """A new Windows fetches a root certificate only when one of its own programs meets it; Python takes those that are there and
    says "certificate verify failed" to a good server. So Windows opens the address once. It checks the certificate as strictly:
    a false one is still refused, by it and then by Python. True: it is worth another try."""
    u = urllib.parse.urlsplit(url)
    if os.name != "nt" or u.scheme != "https" or u.hostname in _asked:
        return False
    _asked.add(u.hostname)
    ps = os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "WindowsPowerShell", "v1.0", "powershell.exe")
    code = ("[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor 3072; "
            "$r = [Net.HttpWebRequest]::Create($env:PORT_VISIT); $r.Method = 'HEAD'; $r.UserAgent = 'port-setup'; $r.Timeout = 30000; "
            "try { $r.GetResponse().Close() } catch [Net.WebException] { if (-not $_.Exception.Response) { exit 1 } }")
    try:
        r = subprocess.run([ps, "-NoProfile", "-NonInteractive", "-Command", code], stdin=subprocess.DEVNULL, capture_output=True,
                           timeout=90, env=dict(os.environ, PORT_VISIT=f"https://{u.netloc}/"))
    except (OSError, subprocess.SubprocessError):
        return False
    urllib.request.install_opener(None)     # the next connection reads Windows' certificates again
    return r.returncode == 0


def why_not(e):
    """An error of the connection in words that help."""
    t = str(e)
    if "CERTIFICATE_VERIFY_FAILED" in t:
        return ("the server's certificate is not accepted. Is the date of this PC right? A company's network or an antivirus "
                "program that reads all traffic can be the reason too: " + t)
    if getattr(e, "code", None) == 407 or "Tunnel connection failed: 407" in t:
        return "the proxy of this network asks for a password. Setup needs a connection without one: " + t
    if "getaddrinfo failed" in t:
        return "there is no connection to the internet, or this network blocks the address: " + t
    return t


def open_url(url, headers=None, plain=False):
    """HTTPS only, also after a redirect (tests: this PC itself). plain: http too, see download()."""
    req = urllib.request.Request(url, headers={**AGENT, **(headers or {})})
    try:
        r = urllib.request.urlopen(req, timeout=120)
    except urllib.error.URLError as e:
        if "CERTIFICATE_VERIFY_FAILED" not in str(e) or not windows_visits(url):
            raise
        r = urllib.request.urlopen(req, timeout=120)
    u = urllib.parse.urlsplit(r.geturl())
    if u.scheme != "https" and u.hostname != "127.0.0.1" and not (plain and u.scheme == "http"):
        r.close()
        raise Stop(f"{url} leads to an address without a safe connection")
    return r


def download(url, path, what, sha256="", content="", size=0, tries=6, wait=3, plain=False):
    """url -> path. Only a file with the right hash gets its name; until then it is <path>.part.
    plain: also over http, which Sony's update servers speak only: allowed because the file's SHA-256 is known."""
    def right(p):
        try:
            return (file_hash(p) == sha256.lower()) if sha256 else (content_hash(p) == content)
        except (zipfile.BadZipFile, OSError):
            return False
    if not sha256 and (plain or not content):
        raise Stop(f"{what}: no hash is known for it, so it is not used")
    if os.path.isfile(path) and right(path):
        return
    part, wrong = path + ".part", 0
    os.makedirs(os.path.dirname(path), exist_ok=True)
    for attempt in range(1, tries + 1):
        try:
            have = os.path.getsize(part) if os.path.isfile(part) and sha256 else 0   # an archive made anew has no fixed bytes to go on from
            if size and have >= size:
                have = 0
            with open_url(url, {"Range": f"bytes={have}-"} if have else None, plain) as r:
                if r.status != 206:
                    have = 0
                total, got, last = have + int(r.headers.get("Content-Length") or 0), have, 0.0
                with open(part, "ab" if have else "wb") as f:
                    for b in iter(lambda: r.read(1 << 20), b""):
                        f.write(b)
                        got += len(b)
                        if time.time() - last >= 1:
                            last = time.time()
                            say(f"progress: {what}: {mb(got)}" + (f" of {mb(total)}" if total > have else ""))
            if total > have and got < total:
                raise OSError(f"the connection was cut after {got} of {total} bytes")
        except OSError as e:
            if getattr(e, "winerror", None) == 112 or getattr(e, "errno", None) == 28:
                raise Stop(f"the drive is full: there is no room for {what}")
            if getattr(e, "code", None) == 416:            # what is there does not fit the file any more
                os.remove(part)
            if attempt == tries:
                raise Stop(f"{what} could not be downloaded: {why_not(e)}. Check the internet connection and start again: what is there is kept")
            say(f"{what}: {why_not(e)}; trying again")
            time.sleep(min(wait * attempt, 15))
            continue
        if right(part):
            retry_os(os.replace, part, path)
            return
        os.remove(part)
        wrong += 1
        if wrong == 2:
            break
        say(f"{what}: what arrived is not the file this port knows, downloading it once more")
    raise Stop(f"{what} does not have the hash this port knows, so it is not used. Try again later or with another connection")


# ---------------------------------------------------------------- unpacking

def unzip(path, to):
    """Every file inside to, or none."""
    root = os.path.realpath(to)
    with zipfile.ZipFile(path) as z:
        for i in z.infolist():
            t = os.path.realpath(os.path.join(root, i.filename))
            if t != root and not t.startswith(root + os.sep):
                raise Stop(f"{os.path.basename(path)} holds a file that would land outside its folder: {i.filename}")
        z.extractall(root)


def windows_tar():
    """Windows' tar.exe when it reads .xz by itself (Windows 11): much faster than Python. Windows 10's starts an xz.exe
    from PATH and can hang on it."""
    t = os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "tar.exe")
    try:
        v = subprocess.run([t, "--version"], capture_output=True, text=True, timeout=20).stdout
    except (OSError, subprocess.SubprocessError):
        return None
    return t if "liblzma" in v else None


def untar(path, to, members, label):
    tar = windows_tar()
    if tar and subprocess.run([tar, "-xf", path, "-C", to] + members, capture_output=True).returncode == 0:
        return
    fresh(to)
    last = 0.0
    with open(path, "rb") as raw, tarfile.open(fileobj=raw, mode="r|xz") as t:
        for m in t:
            if any(m.name == w or m.name.startswith(w + "/") for w in members):
                t.extract(m, to, filter="data")            # refuses links and paths that lead outside
            if time.time() - last >= 2:
                last = time.time()
                say(f"progress: unpacking {label}: {100 * raw.tell() // os.path.getsize(path)}%")


HOLDS = {"sdl3": ("cmake/SDL3Config.cmake", "lib/x64/SDL3.dll", "lib/x64/SDL3.lib"), "vulkan": ("include/vulkan/vulkan.h",),
         "glslang": ("CMakeLists.txt",), **port_paths.HOLDS}


def is_ready(p, holds=()):
    """Unpacked to the end, this version, and nothing taken out since (by a virus scanner)."""
    try:
        with open(os.path.join(p["to"], ".ready")) as f:
            return f.read().strip() == p["label"] and all(os.path.exists(os.path.join(p["to"], n)) for n in holds)
    except OSError:
        return False


def get_part(p):
    arc = os.path.join(DL, p.get("name") or urllib.parse.unquote(p["url"].rsplit("/", 1)[1]))
    download(p["url"], arc, p["label"], p.get("sha256", ""), p.get("content", ""), p["size"])
    say(f"unpacking {p['label']}")
    tmp = p["to"] + ".unpack"
    fresh(tmp)
    if arc.endswith(".zip"):
        unzip(arc, tmp)
    else:
        members = [p["top"] + "/" + k for k in p["keep"]]
        untar(arc, tmp, members, p["label"])
        gone = [m for m in members if not os.path.exists(os.path.join(tmp, *m.split("/")))]
        if gone:
            raise Stop(f"unpacking {p['label']} failed: {', '.join(gone)} did not come out")
    remove_tree(p["to"])
    retry_os(os.replace, os.path.join(tmp, p["top"]) if p["top"] else tmp, p["to"])
    remove_tree(tmp)
    with open(os.path.join(p["to"], ".ready"), "w") as f:  # last: a folder without it is fetched again
        f.write(p["label"] + "\n")
    os.remove(arc)


# ---------------------------------------------------------------- the upscalers of NVIDIA and AMD

def upscalers():
    with open(os.path.join(HERE, "upscalers.json"), encoding="utf-8") as f:
        return json.load(f)


def missing_upscalers():
    """Those neither set for this PC (config.local.json) nor in deps with every file of the right size."""
    cfg = port_paths._config()
    deps = cfg.get("deps") or DEPS

    def there(p):
        return all(os.path.isfile(f) and os.path.getsize(f) >= i["size"]          # (a checkout may have other line ends)
                   for i in p["files"] for f in [os.path.join(deps, p["folder"], i["to"])])
    return [k for k, p in upscalers().items() if not cfg.get(k) and not there(p)]


def get_upscaler(p):
    """Each file straight from its maker's repository. The game is the same without them (FSR 1 and FSR 2 are built in), so
    a server that does not answer is no reason to stop."""
    try:
        for i in p["files"]:
            download(p["url"] + i["path"], os.path.join(DEPS, p["folder"], *i["to"].split("/")), p["label"], i["sha256"], size=i["size"], tries=3)
        say(f"{p['label']}: ready")
    except Stop as e:
        say(f"{e}")
        say(f"{p['label']} is left out this time; the next Setup asks again")


# ---------------------------------------------------------------- MSVC and the Windows SDK

def signed_by_microsoft(path):
    """Does the file carry a signature that Windows finds valid and that is Microsoft's? (.exe, .dll, .msi)"""
    ps = os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "WindowsPowerShell", "v1.0", "powershell.exe")
    env = {k: v for k, v in os.environ.items() if k.upper() != "PSMODULEPATH"}      # (PowerShell 7's modules do not load in 5.1)
    r = subprocess.run([ps, "-NoProfile", "-NonInteractive", "-Command",
                        "$s = Get-AuthenticodeSignature -LiteralPath $env:PORT_SIGNED; \"$($s.Status)|$($s.SignerCertificate.Subject)\""],
                       capture_output=True, text=True, env=dict(env, PORT_SIGNED=os.path.abspath(path)))
    status, _, who = r.stdout.strip().partition("|")
    return status == "Valid" and "O=Microsoft Corporation" in who


def from_microsoft(url):
    u = urllib.parse.urlsplit(url)
    if u.scheme != "https" or not ("." + (u.hostname or "")).endswith(MICROSOFT):
        raise Stop(f"Microsoft's package list names an address that is not Microsoft's: {url}")
    return url


def read_json(url):
    for attempt in (1, 2, 3):
        try:
            with open_url(from_microsoft(url)) as r:
                from_microsoft(r.geturl())
                return json.loads(r.read())
        except OSError as e:
            if attempt == 3:
                raise Stop(f"Microsoft's package list could not be read: {why_not(e)}. Check the internet connection and start again")
            time.sleep(3)


def nearest(versions, want):
    return want if want in versions else min(versions, key=lambda v: abs(float(v) - float(want)))


def plan_msvc(read=read_json):
    """([(payload, "vsix" or "msi")], every file of the SDK by name, versions) from Microsoft's list."""
    channel = read(CHANNEL)
    vs = next(i for i in channel["channelItems"] if i["id"] == "Microsoft.VisualStudio.Manifests.VisualStudio")
    packages = {}
    for p in read(vs["payloads"][0]["url"])["packages"]:
        packages.setdefault(p["id"].lower(), []).append(p)
    msvc, sdk = {}, {}
    for pid in packages:
        if pid.startswith("microsoft.vc.") and pid.endswith(".tools.hostx64.targetx64.base") and "premium" not in pid:
            v = ".".join(pid.split(".")[2:4])
            if v[0].isdigit():
                msvc[v] = pid
        elif pid.startswith(("microsoft.visualstudio.component.windows10sdk.", "microsoft.visualstudio.component.windows11sdk.")):
            v = pid.split(".")[-1]
            if v.isdigit():
                sdk[v] = pid
    sv = nearest(list(sdk), SDK_VERSION)
    full = msvc[nearest(list(msvc), MSVC_VERSION)][len("microsoft.vc."):-len(".tools.hostx64.targetx64.base")]
    # crt.x64.desktop.base: the static runtime; crt.x64.store.base, whatever its name says: the import libraries of the other
    files = []
    for name in ("crt.headers.base", "crt.x64.desktop.base", "crt.x64.store.base", "tools.hostx64.targetx64.base"):
        p = next(p for p in packages[f"microsoft.vc.{full}.{name}"] if p.get("language") in (None, "en-US"))
        files += [(pl, "vsix") for pl in p["payloads"]]
    of_sdk = packages[next(iter(packages[sdk[sv]][0]["dependencies"])).lower()][0]
    want = ["Windows SDK for Windows Store Apps Tools", "Windows SDK for Windows Store Apps Headers",
            "Windows SDK for Windows Store Apps Headers OnecoreUap", "Windows SDK for Windows Store Apps Libs",
            "Universal CRT Headers Libraries and Sources", "Windows SDK Desktop Libs x64"]
    for t in ("x86", "x64", "arm", "arm64"):
        want += [f"Windows SDK Desktop Headers {t}", f"Windows SDK OnecoreUap Headers {t}"]
    pay = {base_name(pl): pl for pl in of_sdk["payloads"]}
    files += [(pay[w + "-x86_en-us.msi"], "msi") for w in sorted(want) if w + "-x86_en-us.msi" in pay]
    return files, pay, full, sv


def base_name(payload):
    """The file's name alone: Microsoft's list has folders in it, and nothing else may lead anywhere."""
    return payload["fileName"].replace("\\", "/").rsplit("/", 1)[-1]


def msi_cabs(path):
    """The names of the .cab files an installer takes its files from (32 letters and .cab)"""
    with open(path, "rb") as f:
        data = f.read()
    i = data.find(b".cab")
    while i >= 0:
        name = data[i - 32:i + 4]
        if i >= 32 and name[:32].isalnum():
            yield name.decode("ascii")
        i = data.find(b".cab", i + 4)


def msi_folder():
    """Where Windows Installer unpacks: it takes only plain paths (it reads "[x]" as a property, and refuses junctions)."""
    def plain(p):
        return all(c.isascii() and (c.isalnum() or c in " _.-\\:()~") for c in p) and \
            os.path.normcase(os.path.realpath(p)) == os.path.normcase(os.path.abspath(p))
    if plain(CACHE):
        return os.path.join(CACHE, "msi")
    for base in (os.environ.get("TEMP"), os.environ.get("ProgramData"), os.environ.get("SystemDrive", "C:") + "\\"):
        if base and plain(base):
            return os.path.join(base, f"port-msi-{os.getpid()}")
    raise Stop("unpacking the Windows SDK needs a folder with a plain name. Move the port to one like C:\\Games\\inFAMOUS and start again")


def get_msvc():
    say("reading Microsoft's package list")
    files, pay, full, sv = plan_msvc()
    d = os.path.join(DL, "msvc")
    msvc_tmp, sdk_tmp, stage = os.path.join(CACHE, "msvc.unpack"), os.path.join(CACHE, "sdk.unpack"), msi_folder()

    def fetch(pl, what):
        path = os.path.join(d, base_name(pl))
        download(from_microsoft(pl["url"]).replace(" ", "%20"), path, what, pl["sha256"], size=pl.get("size", 0))
        return path

    try:
        for old in glob.glob(os.path.join(glob.escape(os.path.dirname(stage)), "port-msi-*")):
            if time.time() - os.path.getmtime(old) > 86400:         # of a Setup that was closed, not of one that runs beside
                shutil.rmtree(old, ignore_errors=True)
        fresh(msvc_tmp)
        fresh(stage)
        for n, (pl, kind) in enumerate(files, 1):
            path = fetch(pl, f"Microsoft's C++ files ({n} of {len(files)})")
            if kind == "vsix":
                unzip(path, msvc_tmp)
                continue
            if not signed_by_microsoft(path):
                raise Stop(f"{base_name(pl)} does not carry Microsoft's signature, so it is not used")
            shutil.copy2(path, stage)
            for c in sorted(set(msi_cabs(path))):
                if c in pay and not os.path.isfile(os.path.join(stage, c)):
                    shutil.copy2(fetch(pay[c], "Windows SDK files"), stage)
        msis = sorted(n for n in os.listdir(stage) if n.lower().endswith(".msi"))
        out = os.path.join(stage, "out")
        os.makedirs(out)
        msiexec = os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "msiexec.exe")
        for n, m in enumerate(msis, 1):
            say(f"progress: unpacking the Windows SDK: {n} of {len(msis)}")
            for _ in range(8):       # /a only unpacks: nothing is installed. 1618: another installation is going on
                # (one string: msiexec wants its quotes inside TARGETDIR="..."; every part is a plain path, see msi_folder)
                r = subprocess.run(f'"{msiexec}" /a "{os.path.join(stage, m)}" /quiet /qn TARGETDIR="{out}"', timeout=900)
                if r.returncode != 1618:
                    break
                time.sleep(15)
            if r.returncode in (1601, 1625):
                raise Stop("Windows Installer, which unpacks Microsoft's files, is switched off on this PC by its administrator")
            if r.returncode:
                raise Stop(f"unpacking {m} failed (Windows Installer says {r.returncode})")
        kits, vc = os.path.join(out, "Windows Kits", "10"), os.path.join(msvc_tmp, "Contents")
        rc = [os.path.join(b, "rc.exe") for b, _, f in os.walk(os.path.join(kits, "bin")) if "rc.exe" in f]
        if not rc or not os.path.isdir(os.path.join(vc, "VC", "Tools", "MSVC")) or not os.path.isdir(os.path.join(kits, "Include")):
            raise Stop("Microsoft's C++ files are not complete after unpacking")
        if not all(map(signed_by_microsoft, rc)):
            raise Stop("rc.exe does not carry Microsoft's signature, so it is not used")
        remove_tree(sdk_tmp)
        shutil.move(kits, sdk_tmp)
        for key, src, label in (("msvc", vc, "MSVC " + full), ("sdk", sdk_tmp, "Windows SDK 10.0." + sv)):
            to = os.path.join(CACHE, key)
            remove_tree(to)
            retry_os(os.replace, src, to)
            with open(os.path.join(to, ".ready"), "w") as f:
                f.write(label + "\n")
            say(f"{label}: ready")
    finally:
        for t in (msvc_tmp, sdk_tmp, stage):
            shutil.rmtree(t, ignore_errors=True)
    remove_tree(d)


def have_cpp():
    """The C++ headers and libraries: the portable ones, or a Visual Studio that was set on purpose and has a Windows SDK with it."""
    if port_paths.get("msvc", required=False) and port_paths.get("sdk", required=False):
        return "tools-cache"
    if port_paths.get("vcvars", required=False):
        import vsenv
        env = {k.upper(): v for k, v in vsenv._vcvars_env().items()}
        if env.get("VCTOOLSINSTALLDIR") and env.get("WINDOWSSDKVERSION", "\\").strip("\\"):
            return "Visual Studio"
    return ""


def missing():
    need = [k for k, p in PARTS.items() if not is_ready(p, HOLDS[k]) and not (k in port_paths.ENV and port_paths.configured(k))]
    # deps/ somewhere else (config.local.json) or put there by hand: used as it is
    deps = port_paths._config().get("deps") or DEPS
    there = {"sdl3": "SDL3-3.4.22/cmake/SDL3Config.cmake", "vulkan": "Vulkan-Headers/include/vulkan/vulkan.h",
             "glslang": "glslang-install-mt/lib/cmake/glslang"}
    need = [k for k in need if not (k in there and os.path.exists(os.path.join(deps, there[k])))]
    return need + ([] if have_cpp() else ["msvc"])


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--accept-msvc-license", action="store_true")
    ap.add_argument("--upscalers", nargs="?", const="all", choices=("all", "dlss", "fidelityfx"),
                    help="also NVIDIA's DLSS and AMD's FSR 3.1, or only one of them: a yes to their licenses")
    ap.add_argument("--list", action="store_true", help="only say what is missing")
    a = ap.parse_args()
    need = missing()
    if a.list:
        print("missing: " + " ".join(need))
        print("upscalers: " + " ".join(missing_upscalers()))
        return
    if "msvc" in need and not a.accept_msvc_license:
        raise Stop(f"the C++ headers and libraries are Microsoft's, under this license: {MSVC_LICENSE}\n"
                   "To accept it: Setup.cmd -AcceptMsvcLicense")
    os.makedirs(DL, exist_ok=True)
    for k in need:
        if k != "msvc":
            get_part(PARTS[k])
            say(f"{PARTS[k]['label']}: ready")
    if "msvc" in need:
        get_msvc()
    if a.upscalers:
        for k in missing_upscalers():
            if a.upscalers in ("all", k):
                get_upscaler(upscalers()[k])
    remove_tree(DL)
    say("everything the build needs is there")


def in_words(e):
    """An error of the drive, for the player."""
    if getattr(e, "winerror", None) in (39, 112) or e.errno == 28:
        return "the drive is full. Make room and start again: what is there is kept"
    if getattr(e, "winerror", None) in (5, 32, 225, 226):
        return (f"Windows does not let Setup use {e.filename or 'a file'} ({e.strerror}). An antivirus program may hold it or have taken "
                "it away: let it leave the port's folder alone, then start again")
    return str(e)


if __name__ == "__main__":
    try:
        main()
    except OSError as e:
        raise Stop(in_words(e))
