#!/usr/bin/env python3
"""One test run of the port on Linux: start, pictures at given seconds, end, a short report. What tools/run.ps1 is on Windows.

    python3 tools/run_linux.py <tag> [NAME=value ...] [--seconds 60] [--shots 10,25,40,55] [--save <folder of saves>] [--play] [--volume 0]

Everything of a run lies in work/runs/<tag>: log, pictures, its own saves and settings. The shader cache of the tests is work/linux-cache,
kept between runs. The player's own files are never read or written. NAME=value: more variables for the program.
--save: the game goes on with the newest save in it by itself. --play: from the world's first frame on it runs, jumps, looks around and
shoots, as tools/play.ps1 has it do.
"""
import argparse
import os
import re
import shutil
import signal
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import start_linux as sl  # noqa: E402

FAULTS = ("VALIDATION", "VK_ERROR", "DEVICE_LOST", "FATAL", " FAULT", "SIGSEGV", "ACCESS_VIOLATION", "ref stuck at", "window disabled", "FAILED")


def test_variables(out, volume):
    v = sl.variables(sl.ROOT, out, out, os.path.join(sl.ROOT, "work", "linux-cache"))
    del v["PS3_LAUNCHER_RESTART"]
    v.update(PS3_LANG="en", PS3_AUDIO_VOLUME=str(volume), PS3_PAD_SDL="0", PS3_NO_MSGBOX="1", SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0",
             PS3_QUALITY_FIRST="0", PS3RECOMP_ASPECT="16:9", PS3RECOMP_KEEP_AWAKE="0", PS3_OVERLAY_HUD="0", PS3RECOMP_FPS_CAP="0",
             PS3_MOVIE_SKIP_AUTO="splash", PS3RECOMP_SHOT_REQ=os.path.join(out, "shot.req"))
    return v


# second, buttons, hold: 0x10000 up/0x20000 down/0x40000 left/0x80000 right = left stick, 0x400000/0x800000 = look (as in tools/play.ps1)
LOOP = ("0:0x10000:6", "2:0x4000", "4:0x4000", "6.5:0x800000:1", "8:0x0400:3.5", "8.8:0x0800", "9.6:0x0800", "10.4:0x0800", "12:0x50000:5",
        "14:0x4000", "17.5:0x8000", "18.3:0x8000", "19.5:0x400000:0.7", "20.5:0x10000:7", "23:0x4000", "28:0x2000")


def inputs(seconds):
    return ",".join(f"w{float(t) + 5 + 30 * n:g}:{rest}" for n in range(int(seconds) // 30 + 1) for t, rest in (e.split(":", 1) for e in LOOP))


def shot(ask, to):
    """The game writes its own last picture into the file whose name it finds in <ask>"""
    if not os.path.exists(ask + ".ready"):
        return False
    with open(ask + ".tmp", "w", encoding="utf-8") as f:
        f.write(to)
    os.replace(ask + ".tmp", ask)
    for _ in range(100):
        if os.path.isfile(to):
            return True
        time.sleep(0.05)
    return False


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("tag")
    ap.add_argument("--seconds", type=float, default=60)
    ap.add_argument("--shots", default="10,25,40,55")
    ap.add_argument("--save", default="")
    ap.add_argument("--play", action="store_true")
    ap.add_argument("--volume", type=int, default=0)
    ap.add_argument("more", nargs="*", metavar="NAME=value")
    a = ap.parse_intermixed_args()
    if not a.tag.replace("_", "").replace("-", "").isalnum():
        sys.exit("a tag is letters, digits, - and _")
    build = os.environ.get("PORT_BUILD") or os.path.join(sl.ROOT, "work", "port", "build")
    out = os.path.join(sl.ROOT, "work", "runs", a.tag)
    shutil.rmtree(out, True)
    saves = os.path.join(out, "gamedata", "dev_hdd0", "home", "00000001", "savedata")
    os.makedirs(os.path.dirname(saves))
    if a.save:
        shutil.copytree(a.save, saves)
    os.makedirs(saves, exist_ok=True)
    v = test_variables(out, a.volume)
    if a.play:
        mark = os.path.join(out, "world.mark")
        v.update(PAD_SCRIPT=inputs(a.seconds), PAD_SCRIPT_WAIT=mark, PS3RECOMP_ENG_WORLD_MARK=mark, PS3_HANG_DUMP="1")
    v.update(x.split("=", 1) for x in a.more)
    os.makedirs(v["PS3RECOMP_VK_SHADER_CACHE"], exist_ok=True)
    env, log = sl.environment(os.environ, v), os.path.join(out, "stderr.log")
    t0, memory = time.time(), "0"
    with open(log, "wb") as err, open(os.path.join(out, "stdout.log"), "wb") as said:
        p = subprocess.Popen([os.path.join(build, "InfamousRecomp"), os.path.join(sl.ROOT, "eboot", "EBOOT.elf")],
                             env=env, cwd=out, stdin=subprocess.DEVNULL, stdout=said, stderr=err)
        try:
            for s in sorted({float(x) for x in a.shots.split(",") if x} | {a.seconds}):
                while time.time() - t0 < s and p.poll() is None:
                    time.sleep(0.1)
                if p.poll() is not None or s >= a.seconds:
                    break
                to = os.path.join(out, f"shot_{s:g}s.png")
                print(f"{s:g} s: {'picture' if shot(v['PS3RECOMP_SHOT_REQ'], to) else 'no picture'}", flush=True)
            alone = p.poll() is not None
            if not alone:
                with open(f"/proc/{p.pid}/status") as f:
                    memory = next((ln.split()[1] for ln in f if ln.startswith("VmRSS")), "0")
        finally:
            if p.poll() is None:
                p.send_signal(signal.SIGTERM)
                try:
                    p.wait(15)
                except subprocess.TimeoutExpired:
                    print("did not close within 15 s, ended by force")
                    p.kill()
                    p.wait()
    print(f"run {a.tag}: {time.time() - t0:.0f} s, {'ENDED BY ITSELF with ' + str(p.returncode) if alone else 'ended here'}, "
          f"memory {int(memory) // 1024} MB, log {os.path.getsize(log) // 1024} KB")
    with open(log, encoding="utf-8", errors="replace") as f:
        print("frames per 10 s: " + " ".join(re.findall(r"C4 10 s: (\d+) frames", f.read())))
        f.seek(0)
        bad = [ln.rstrip()[:200] for ln in f if any(w in ln for w in FAULTS)]
    print(f"{len(bad)} lines that name a fault" + "".join("\n    " + x for x in bad[:12]))
    return 1 if alone and p.returncode else 0


if __name__ == "__main__":
    sys.exit(main())
