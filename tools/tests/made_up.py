"""Made-up things for the tests of Setup: disc images, packages, copies of the game, stand-ins for ps3tool and tools/edition.py, a system
software. Nothing of a real game or console.
    python -I made_up.py iso <folder> <image> [--key <n>]     the folder as a disc image; with a key its files are "encrypted"
    python -I made_up.py copy <folder> <title ID> [<title> <category> <version> <program>]     a copy of the game (copy())
    python -I made_up.py pkg <folder> <package> <content ID> [update]                          the folder as a package
    python -I made_up.py port <port folder>                   the stand-ins, and a tools/sony_files.py that knows them
"""
import hashlib
import json
import os
import re
import struct
import sys

S = 2048
PROGRAM = b"\x7fELF" + bytes(range(1, 61))
MODULES = ("liblv2", "libsysmodule", "libsre")

# "encrypted" program: SCE\0 before it, or store_program(). System software: any file that begins with PUP. "Encrypted" image: its files xor
# the key. Package: package().
PS3TOOL = b'''import hashlib, os, struct, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
mode, args = sys.argv[1], sys.argv[2:]
key = None
if args[0] == "--dkey":
    key = int(open(args[1]).read())
    args = args[2:]
raps = []
while args[0] == "--rap":
    raps.append(open(args[1], "rb").read())
    args = args[2:]
src, out = args
with open(src, "rb") as f:
    b = f.read(1 << 20)
if mode == "decrypt":
    if b[:4] != b"SCE\\0":
        sys.exit("made up: this is not encrypted")
    n = b.find(b"NPD\\0")
    if n >= 0 and b[n + 11] != 3 and hashlib.md5(b[n + 16:n + 64].rstrip(b"\\0")).digest() not in raps:
        sys.exit("made up: no license opens it")
    open(out, "wb").write(b[b.index(b"\\x7fELF"):] if n >= 0 else b[4:])
elif mode == "pkg":
    n, files = struct.unpack_from(">Q", b, 0x20)[0], open(src, "rb").read()
    while n < len(files):
        name, size = struct.unpack_from(">II", files, n)
        t = os.path.join(out, *files[n + 8:n + 8 + name].decode().split("/"))
        os.makedirs(os.path.dirname(t), exist_ok=True)
        open(t, "wb").write(files[n + 8 + name:n + 8 + name + size])
        n += 8 + name + size
elif mode == "pup":
    if b[:3] != b"PUP":
        sys.exit("made up: no system software")
    d = os.path.join(out, "sys", "external")
    os.makedirs(d)
    for m in ("liblv2", "libsysmodule", "libsre", "libother"):
        open(os.path.join(d, m + ".sprx"), "wb").write(b"SCE\\0\\x7fELF" + m.encode())
elif mode == "iso":
    if key is None:
        sys.exit("made up: no key")
    sys.path.insert(0, os.environ.get("MADE_UP_TOOLS") or os.path.join(root, "tools"))
    import game_image
    with game_image.Iso(src) as iso:
        for p, w in list(iso.files("PS3_GAME")) + list(iso.files("PS3_UPDATE")) + [("PS3_DISC.SFB", iso.find("PS3_DISC.SFB"))]:
            t = os.path.join(out, *p.split("/"))
            os.makedirs(os.path.dirname(t), exist_ok=True)
            open(t, "wb").write(bytes(c ^ key for n, size in w for c in iso.read(n, size)))
'''


# tools/edition.py: the port "cannot use" a program with MADE-UP-UNKNOWN in it
EDITION = '''import json, os, sys
a = dict(zip(sys.argv[1::2], sys.argv[2::2]))
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.makedirs(a["--out"], exist_ok=True)
b = open(a["--elf"], "rb").read()
if b"MADE-UP-SILENT" not in b:
    open(os.path.join(a["--out"], "report.txt"), "w").write("made up")
assert b[:4] == b"\\x7fELF"
if b"MADE-UP-FAULT" in b:
    sys.exit("made up: a fault")
if b"MADE-UP-UNKNOWN" in b:
    print("made up: its program is another one. Please send a report, so that it can be added.")
    sys.exit(3)
t = json.load(open(os.path.join(root, "titles", "BCUS98119.json")))
json.dump(dict(t, title_id=a["--title-id"], toc="0x1", archives=[dict(x, bytes=0) for x in t["archives"]]), open(os.path.join(a["--out"], "title.json"), "w"))
'''


def sfo(**texts):
    """A PARAM.SFO"""
    keys, data, entries = b"", b"", b""
    for k, v in sorted(texts.items()):
        b = v.encode() + b"\0"
        entries += struct.pack("<HHIII", len(keys), 0x0204, len(b), len(b), len(data))
        keys, data = keys + k.encode() + b"\0", data + b
    at = 20 + len(entries)
    return b"\0PSF" + struct.pack("<IIII", 0x101, at, at + len(keys), len(texts)) + entries + keys + data


def archive(*files, block=65536):
    """A PSARC with files of these lengths: whole blocks (0 in the table) and one that is packed smaller"""
    sizes, entries, data = [], b"", b""
    table = 32 + 30 * len(files) + 2 * sum(-(-n // block) for n in files)
    for n in files:
        entries += bytes(16) + struct.pack(">I", len(sizes)) + n.to_bytes(5, "big") + (table + len(data)).to_bytes(5, "big")
        while n > 0:
            packed = block if n >= block else n // 2 + 1
            sizes.append(packed % block)
            data, n = data + bytes([len(sizes)]) * packed, n - block
    return struct.pack(">4sI4sIIIII", b"PSAR", 0x10004, b"zlib", table, 30, len(files), block, 0) + entries + b"".join(struct.pack(">H", n) for n in sizes) + data


def store_program(content_id, body=PROGRAM, kind=2):
    """A program as the PlayStation Store's are: it names its license. kind 3: it needs none"""
    npd = b"NPD\0" + struct.pack(">III", 1, kind, 1) + content_id.encode().ljust(48, b"\0")
    return (b"SCE\0".ljust(0x58, b"\0") + struct.pack(">QQ", 0x70, 16 + len(npd))).ljust(0x80, b"\0") + npd + body


def license_file(content_id):
    return hashlib.md5(content_id.encode()).digest()


def package(files, content_id, update=False, free=False):
    data = b"".join(struct.pack(">II", len(n.encode()), len(b)) + n.encode() + b for n, b in files.items())
    facts = struct.pack(">III", 1, 4, 3 if free else 2) + struct.pack(">III", 2, 4, 4 if update else 5)
    at = 0xC0 + len(facts)
    head = b"\x7fPKG" + struct.pack(">IIIIIQQQ", 0x80000001, 0xC0, 2, len(facts), 1, at + len(data), at, len(data))
    return head.ljust(0x30, b"\0") + content_id.encode().ljust(0x90, b"\0") + facts + data


def copy(title_id="BCES00220", title="inFAMOUS\u2122", category="DG", version="01.00", program=b"SCE\0" + PROGRAM):
    """What is in PS3_GAME, or in the folder of a copy from the store"""
    return {"PARAM.SFO": sfo(TITLE_ID=title_id, TITLE=title, CATEGORY=category, APP_VER=version), "USRDIR/EBOOT.BIN": program,
            "USRDIR/cache/psarc/install1/infamous1.psarc_s": archive(200000, 7), "USRDIR/cache/psarc/install2/infamous2.psarc_s": archive(70000),
            "USRDIR/cache/psarc/install1/more.psarc": archive(5), "USRDIR/sounds/a.mp3": b"sound"}


def put(files, folder):
    for n, b in files.items():
        p = os.path.join(folder, *n.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(b)
    return folder


def files_of(top):
    out = {}
    for d, _, fs in os.walk(top):
        for n in fs:
            with open(os.path.join(d, n), "rb") as f:
                out[os.path.relpath(os.path.join(d, n), top).replace("\\", "/")] = f.read()
    return out


def blob(b):
    return hashlib.sha1(b"blob %d\0" % len(b) + b).hexdigest()


def software(urls=("http://127.0.0.1:9/x",)):
    """(the file, what tools/firmware.json says about it)"""
    pup = b"PUP" + bytes(range(256)) * 64
    return pup, dict(version="4.93", file="PS3UPDAT.PUP", bytes=len(pup), sha256=hashlib.sha256(pup).hexdigest(), urls=list(urls),
                     modules={m: hashlib.sha256(b"\x7fELF" + m.encode()).hexdigest() for m in MODULES})


def both(n, size):
    return struct.pack("<" + size, n) + struct.pack(">" + size, n)


def record(name, sector, size, flags=0):
    b = both(sector, "I") + both(size, "I") + bytes(7) + bytes([flags, 0, 0]) + both(1, "H") + bytes([len(name)]) + name
    b += b"" if len(name) % 2 else b"\0"
    return bytes([len(b) + 2, 0]) + b


def make_iso(files, joliet=True, pieces=1, names=None, mark=b""):
    """{path: bytes} -> an image. pieces: every file of more than one sector lies in so many pieces. names: {name: other raw name}"""
    names, data, at = names or {}, [], 0
    tree = {"": []}
    for p in sorted(files):
        parts = p.split("/")
        for i in range(len(parts)):
            up = "/".join(parts[:i])
            if parts[i] not in tree.setdefault(up, []):
                tree[up].append(parts[i])
    first = 40                                                 # (the descriptors end at 19; folders from 20 on: 2 trees, a sector each)
    folders = sorted(tree)
    first = max(first, 20 + 4 * 2 * len(folders))
    where = {}
    for p, b in sorted(files.items()):
        n = max(1, min(pieces, -(-len(b) // S)))
        step = -(-(-(-len(b) // S)) // n) * S or S
        where[p] = []
        for i in range(n):
            part = b[i * step:(i + 1) * step]
            where[p].append((first + at, len(part)))
            data.append(part.ljust(-(-len(part) // S) * S or S, b"\0"))
            at += len(data[-1]) // S

    def folder_sectors(uni, base):
        out, sector = b"", {f: base + 4 * i for i, f in enumerate(folders)}
        for f in folders:
            up = f.rsplit("/", 1)[0] if "/" in f else ""
            rs = [record(b"\0", sector[f], 4 * S, 2), record(b"\1", sector[up], 4 * S, 2)]
            for n in tree[f]:
                p = f"{f}/{n}" if f else n
                raw = names.get(n, n)
                raw = raw.encode("utf-16-be") if uni else raw.upper().encode("latin-1", "replace").replace(b"?", b"_")
                if p in tree:
                    rs.append(record(raw, sector[p], 4 * S, 2))
                else:
                    raw += ";1".encode("utf-16-be" if uni else "latin-1")
                    rs += [record(raw, s, size, 0x80 if i < len(where[p]) - 1 else 0) for i, (s, size) in enumerate(where[p])]
            b = b""
            for r in rs:
                if len(b) % S + len(r) > S:                     # an entry never goes over the end of a sector
                    b = b.ljust(-(-len(b) // S) * S, b"\0")
                b += r
            assert len(b) <= 4 * S
            out += b.ljust(4 * S, b"\0")
        return out
    plain, wide = 20, 20 + 4 * len(folders)
    head = bytearray(16 * S)
    head[0xF70:0xF70 + len(mark)] = mark

    def descriptor(kind, root):
        d = bytearray(S)
        d[0:7] = bytes([kind]) + b"CD001\1"
        if root:
            d[156:190] = record(b"\0", root, 4 * S, 2)
        if kind == 2:
            d[88:91] = b"%/E"
        return bytes(d)
    b = bytes(head) + descriptor(1, plain) + (descriptor(2, wide) if joliet else b"") + descriptor(255, 0)
    b = b.ljust(20 * S, b"\0") + folder_sectors(False, plain) + folder_sectors(True, wide)
    return b.ljust(first * S, b"\0") + b"".join(data)


def main():
    if sys.argv[1] == "iso":
        top, out = sys.argv[2:4]
        key = int(sys.argv[5]) if len(sys.argv) > 4 else 0
        with open(out, "wb") as f:
            f.write(make_iso({n: b.translate(bytes(c ^ key for c in range(256))) for n, b in files_of(top).items()}))
        return
    if sys.argv[1] == "copy":
        # <program>: a word that is put into it (EDITION); with a store's title ID it needs its license, and the word is after a content ID
        top, more = sys.argv[2], dict(zip(("title_id", "title", "category", "version"), sys.argv[3:]))
        word = sys.argv[7] if len(sys.argv) > 7 else ""
        content, _, word = word.rpartition(" ")
        body = PROGRAM + word.encode()
        put(copy(program=store_program(content, body) if content else b"SCE\0" + body, **more), top)
        return
    if sys.argv[1] == "pkg":
        with open(sys.argv[3], "wb") as f:
            f.write(package(files_of(sys.argv[2]), sys.argv[4], update=len(sys.argv) > 5))
        return
    port = sys.argv[2]
    pup, fw = software()
    p = os.path.join(port, "tools", "sony_files.py")
    with open(p, encoding="utf-8") as f:
        text = f.read()
    text, n = re.subn(r"(?m)^PS3TOOL = dict\(.*\)$", f'PS3TOOL = dict(commit="x", blob="{blob(PS3TOOL)}", size={len(PS3TOOL)})', text)
    text, m = re.subn(r"(?ms)^PS3TOOL_URLS = \(.*?\)", 'PS3TOOL_URLS = ("http://127.0.0.1:9/{commit}",)', text, count=1)
    assert n == 1 and m == 1
    with open(p, "w", encoding="utf-8") as f:
        f.write(text)
    with open(os.path.join(port, "tools", "firmware.json"), "w") as f:
        json.dump(fw, f)
    for name, b in (("tools-cache/ps3tool.py", PS3TOOL), ("tools/edition.py", EDITION.encode()), ("Sony files/my download.bin", pup)):
        os.makedirs(os.path.dirname(os.path.join(port, name)), exist_ok=True)
        with open(os.path.join(port, name), "wb") as f:
            f.write(b)


if __name__ == "__main__":
    main()
