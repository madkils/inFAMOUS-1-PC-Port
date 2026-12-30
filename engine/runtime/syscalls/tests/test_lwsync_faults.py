"""Builds and runs test_lwsync.c, then once more for each fault put into a copy of the sources: every one must be found.

    python -P engine/runtime/syscalls/tests/test_lwsync_faults.py <folder for the programs> [--only <n> ..] [--clean-only]
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ENGINE = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
sys.path.insert(0, os.path.join(os.path.dirname(ENGINE), "tools"))
from vsenv import vs_env

LWSYNC, LWMUTEX = "runtime/syscalls/sys_lwsync.c", "libs/system/pc_lwmutex.c"
FAULTS = [
    ("the sleeper is never called", LWSYNC, "    if (bell) WakeByAddressSingle(bell);\n}", "    (void)bell;\n}"),
    ("falls asleep without looking whether it was called", LWSYNC,
     "    if (!__atomic_compare_exchange_n(&w->woken, &up, ASLEEP, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return 1;",
     "    (void)up; __atomic_store_n(&w->woken, ASLEEP, __ATOMIC_RELEASE);"),
    ("\"nobody waits\" is always said", LWSYNC, "return s_pc && c && !__atomic_load_n(&c->sq, __ATOMIC_ACQUIRE);", "return s_pc && c;"),
    ("the mutex's count of waiters is not raised", LWMUTEX, "    addWaiting(mutex, 1);                       /* one more in the mutex's queue", "    /* one more in the mutex's queue"),
    ("the time is over, but the mutex had been handed over", LWSYNC, "if (over || w->woken == WOKEN) {", "if (!over && w->woken == WOKEN) w->ret = (int32_t)CELL_ETIMEDOUT;\n        if (over || w->woken == WOKEN) {"),
    ("a signalled sleeper gives up when its time is over", LWSYNC, "const int over = w->woken != WOKEN && unqueue(q, w);", "const int over = w->woken != WOKEN && (unqueue(q, w) || (mq && unqueue(mq, w)));"),
    ("a sleeper stays counted", LWSYNC, "static void uncount(waiter* w)\n{\n", "static void uncount(waiter* w)\n{\n    if (w->woken == ASLEEP) return;\n"),
    ("the next owner of the mutex is not called by a wait", LWSYNC, "if (w2) bell = awake(w2); }\n    const int32_t r = wait_queued", "if (w2) awake(w2); }\n    const int32_t r = wait_queued"),
    ("the last in the queue comes first", LWSYNC, "    w->next = NULL;\n    while (*q) q = &(*q)->next;\n", "    w->next = *q;\n"),
    ("priorities are ignored", LWSYNC, "    if (protocol == SYNC_PRIORITY) {\n        int32_t bp", "    if (protocol == 77) {\n        int32_t bp"),
    ("nobody there: the wrong answer", LWSYNC, "!lwc_trace_on())\n        return mode == 3 ? (int32_t)CELL_ENOENT", "!lwc_trace_on())\n        return mode == 3 ? (int32_t)CELL_EPERM"),
    ("a time limit that ends too early", LWSYNC, "            if (el >= timeout_us) return 0;\n            const uint64_t left = (timeout_us - el + 999) / 1000;",
     "            if (el >= timeout_us / 2) return 0;\n            const uint64_t left = (timeout_us / 2 - el + 999) / 1000;"),
    ("a time limit that ends too early after a call for nothing", LWSYNC, "            if (el >= timeout_us) return 0;\n            const uint64_t left", "            if (el >= timeout_us / 2) return 0;\n            const uint64_t left"),
    ("a signal to all calls only the first", LWSYNC, "for (int i = 0; i < nbells; i++) WakeByAddressSingle(bells[i]);", "if (nbells) WakeByAddressSingle(bells[0]);"),
    ("the film loader's stop is not seen", "libs/game/inf1_film_threads.c", "|| !none(first_in(manager, load(table + 4)), STOPS, 0)", ""),
]

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("out")
ap.add_argument("--only", type=int, nargs="*")
ap.add_argument("--clean-only", action="store_true")
a = ap.parse_args()
ENV = vs_env()
os.makedirs(a.out, exist_ok=True)


def read(name):
    with open(os.path.join(ENGINE, name), encoding="utf-8", newline="") as f:
        return f.read().replace("\r\n", "\n")


def run(tag, fault):
    """0 = passes; else what the test said"""
    files = {LWSYNC: None, LWMUTEX: None, "libs/game/inf1_film_threads.c": None}
    if fault:
        _, name, old, new = fault
        text = read(name)
        if text.count(old) != 1:
            sys.exit(f"fault \"{fault[0]}\": its place is there {text.count(old)} times in {name}")
        base = os.path.dirname(os.path.join(ENGINE, name)).replace("\\", "/")
        lines = []
        for line in text.replace(old, new).split("\n"):             # the copy lies elsewhere: its own includes by their full path
            if line.startswith('#include "../'):
                line = line.replace('#include "', f'#include "{base}/', 1)
            lines.append(line)
        files[name] = os.path.join(a.out, f"{tag}_{os.path.basename(name)}").replace("\\", "/")
        with open(files[name], "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines))
    path = lambda n: files[n] or os.path.join(ENGINE, n).replace("\\", "/")
    exe = os.path.join(a.out, f"{tag}.exe")
    cmd = ["clang", "-O2", "-Wall", "-Wno-unused-function", "-Wno-unused-but-set-variable", "-D_CRT_SECURE_NO_WARNINGS", f'-DLWSYNC="{path(LWSYNC)}"',
           "-I", os.path.join(ENGINE, "include"), "-I", os.path.join(ENGINE, "runtime", "ppu"), "-I", os.path.join(ENGINE, "runtime", "syscalls"),
           os.path.join(HERE, "test_lwsync.c"), path(LWMUTEX), path("libs/game/inf1_film_threads.c"),
           os.path.join(ENGINE, "runtime", "diag", "ps3_syncstats.c"), "-lsynchronization", "-o", exe]
    r = subprocess.run(cmd, env=ENV, capture_output=True, text=True)
    if r.returncode:
        sys.exit(f"{tag} does not compile:\n{r.stdout}{r.stderr}")
    if not fault and r.stderr:
        print(r.stderr)
    env = dict(ENV, PS3_SYNC_STATS="1")
    r = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=300)
    return r.returncode, r.stdout, r.stderr


missed = 0
if not a.only:
    code, out, err = run("as_it_is", None)
    print(out + err)
    if code:
        sys.exit("the test itself fails")
if not a.clean_only:
    for i, fault in enumerate(FAULTS):
        if a.only and i not in a.only:
            continue
        code, out, err = run(f"fault{i}", fault)
        said = [s for s in err.split("\n") if s.startswith(("line ", "FAILED", "  result"))]
        first = said[0][:150] if said else f"ended with {code}, but no check said why"
        print(f"{'found ' if code else 'MISSED'} {i:2d} {fault[0]}: {first}", flush=True)
        missed += not code
sys.exit(1 if missed else 0)
