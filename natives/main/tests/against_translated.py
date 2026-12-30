"""Compare PC versions with the translated functions they replace, without the game.

    python -P natives/main/tests/against_translated.py <test>.cpp --port <work/port of a finished build> [--image <EBOOT.elf>] [--isa v2] [--keep <dir>] [-- <arguments of the test>]

The test's first lines name what it needs:
    // pc: <files of natives/main>
    // translated: <addresses of the functions that run translated, with everything of theirs that shall run for real>
The translated bodies are taken out of the port folder of this PC when the test is built; none of them are in this repository.
Every other function of the game that either side calls is a stub (translated_harness.h): it notes the call and its arguments, so
the order of the calls is compared, too.
"""
import argparse, glob, os, re, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import build_module as bm


def translated(port, wanted):
    """-> the head every translated file has, {address: text}"""
    folder = os.path.join(port, "recompiled")
    head, found = "", {}
    for name in sorted(os.listdir(folder)):
        if not re.fullmatch(r"ppu_recomp_\d+\.cpp", name) or len(found) == len(wanted):
            continue
        with open(os.path.join(folder, name), encoding="utf-8", errors="replace") as f:
            text = f.read()
        first = re.search(r"^void func_", text, re.M)
        if not first:
            continue
        head = head or text[:first.start()]
        for a in wanted - set(found):
            m = re.search(r"^void func_%08X(_lifted)?\(ppu_context\* ctx\) \{\n.*?^\}" % a, text, re.M | re.S)
            if m:
                found[a] = m.group(0).replace("func_%08X_lifted(" % a, "func_%08X(" % a, 1)
    return head, found


def host_environment():
    """INCLUDE and LIB of the newest Visual Studio and Windows kit, where no developer prompt has set them"""
    env = dict(os.environ)
    if env.get("INCLUDE") and env.get("LIB"):
        return env
    newest = lambda pattern: (sorted(glob.glob(pattern)) or [""])[-1]
    vc = newest(r"C:\Program Files*\Microsoft Visual Studio\20??\*\VC\Tools\MSVC\*")
    kit = r"C:\Program Files (x86)\Windows Kits\10"
    include, lib = newest(kit + r"\Include\10.*"), newest(kit + r"\Lib\10.*")
    env["INCLUDE"] = ";".join([vc + r"\include"] + [os.path.join(include, k) for k in ("ucrt", "shared", "um")])
    env["LIB"] = ";".join([vc + r"\lib\x64"] + [os.path.join(lib, k, "x64") for k in ("ucrt", "um")])
    return env


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("test")
    ap.add_argument("--port", default=os.path.join(ROOT, "work", "port"))
    ap.add_argument("--image", default="")
    ap.add_argument("--isa", default="v3", choices=("v3", "v2"))
    ap.add_argument("--keep", default="")
    ap.add_argument("rest", nargs="*")
    a = ap.parse_args()
    test = os.path.join(HERE, os.path.basename(a.test))
    with open(test, encoding="utf-8") as f:
        text = f.read()
    listed = lambda word: " ".join(re.findall(r"^// %s: *(.*)$" % word, text, re.M)).split()
    pc = [os.path.join(ROOT, "natives", "main", f) for f in listed("pc")]
    wanted = {int(x, 16) for x in listed("translated")}
    head, bodies = translated(a.port, wanted)
    missing = wanted - set(bodies)
    if missing:
        sys.exit("not in the port folder: " + " ".join("%08X" % m for m in sorted(missing)))
    named = set()
    for part in list(bodies.values()) + [text] + [open(f, encoding="utf-8").read() for f in pc]:
        named |= {int(x, 16) for x in re.findall(r"\bfunc_([0-9A-F]{8})\b", part)}
    out = a.keep or tempfile.mkdtemp(prefix="against_translated_")
    os.makedirs(out, exist_ok=True)
    body = head + "\n".join(bodies[x] for x in sorted(bodies)) + "\n"
    body += 'extern "C" void harness_stub(ppu_context* ctx, uint32_t address);\n'
    for x in sorted(named - wanted):
        body += "void func_%08X(ppu_context* ctx) { harness_stub(ctx, 0x%08Xu); }\n" % (x, x)
    rows = sorted(named | wanted)
    body += 'extern "C" const func_entry function_table[] = {\n' + "".join('{0x%08XULL, func_%08X, ""},\n' % (x, x) for x in rows) + "{0, 0, 0}};\n"
    body += 'extern "C" const uint64_t function_table_count = %d;\n' % len(rows)
    generated = os.path.join(out, "translated.cpp")
    with open(generated, "w", encoding="utf-8") as f:
        f.write(body)
    cc, _, _ = bm.find_llvm("windows", "")
    engine = os.path.join(ROOT, "engine")
    flags = ["/O2", "/DNDEBUG", "/MT", "-std:c++20", "/w", "/EHs-c-", "/GS-", "-fno-strict-aliasing", "-fwrapv", "/clang:-ffp-contract=off", "/bigobj",
             "/arch:AVX2" if a.isa == "v3" else "/clang:-march=x86-64-v2"]
    flags += ["-I" + p for p in (os.path.join(a.port, "recompiled"), os.path.join(engine, "include"), os.path.join(engine, "runtime", "ppu"),
                                 os.path.join(engine, "runtime", "memory"), os.path.join(engine, "runtime", "spu"), os.path.join(ROOT, "natives", "main"), HERE)]
    exe = os.path.join(out, "test.exe")
    r = subprocess.run([cc] + flags + [test, generated] + pc + ["/Fo" + out + os.sep, "/Fe" + exe, "/link", "/STACK:16777216"], env=host_environment())
    if r.returncode:
        sys.exit(r.returncode)
    sys.exit(subprocess.run([exe, a.image] + a.rest).returncode)


main()
