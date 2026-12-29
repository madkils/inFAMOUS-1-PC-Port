"""inf1_regions.py [--spu DIR] [--plain DIR] : region code for the hot WWS job modules (engine/tools/spu_regions.py).

Runs after the job modules are lifted into <spu>. Lifts the same modules once more without the lifter's own optimisations
into <plain>, then writes <spu>/rg_<module>/spu_recomp.c and the gate lines in <spu>/<module>/spu_recomp.c. A module that
has gates already is refused: lift it first. PS3_SPU_REGIONS=0 runs the ordinary lift in the same build.
Checked 2026-12-25 with 2815 recorded jobs, plain and with --poison (CONTINUAR.txt section 21)."""
import argparse, json, os, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MODULES = {
    # 220: its item loop is C (base/infamous1/natives_spu/job220_native.c, j220_items)
    "jobmod_e8de8458194f_edf40": "round:inline:once:head=FBA8:loop=FBA8/j220_items/1.83.84.85.86.87.88.89.90.91.92.93.94.95.96.99.100.101.102/83.85.86.88.89.90.91.92.93.94.96.99.100.80.81/80.81.101DC",
    # 205: its command loop and list machine are C (base/infamous1/natives_spu/job205_native.c, j205_walk)
    "jobmod_50f371dc382d_e3d90": "round:inline:once:loop=4D60+4DF8/j205_walk/1.82.84.87.89.90.91.92.93.94.95.98.99.102.105.106.108/82.84.89.90.92.93.94.95.98.105",
   
    "jobmod_2e6aac472eee_ec2c0": "round:inline:thread", "jobmod_0308a0f1346d_e4e10": "round:inline",
    "jobmod_153e826b5ad3_e64e0": "round:inline", "jobmod_54e4b59fdaf0_e2128": "round:inline",
    "jobmod_885c18ea5ccd_e4ae8": "round:inline", "jobmod_c4539324c102_ebac8": "round:inline",
    "jobmod_cbe85abb417c_e12058": "round:inline", "jobmod_d46637430ef9_e5bb8": "round:inline",
    "jobmod_6cbbde2f1bfc_e9d68": "round:inline", 
    # 211: its triangle compaction is C (base/infamous1/natives_spu/job211_native.c, j211_tris)
    "jobmod_8be4e1baa334_e27d0": "round:loop=40D0/j211_tris/13.14.15.20.22.23/13.15.20"}
# The sound's SPURS tasks are SPU ELFs of their own (spu/images), lifted by build_spu_workloads.py (2026-12-25)
IMAGES = ("spu_0002_at_0068FE00", "spu_0003_at_006A3800", "spu_0004_at_006BF480", "spu_0005_at_006D7700")
ap = argparse.ArgumentParser(); S = os.path.join(ROOT, "work", "port", "spu")
ap.add_argument("--spu", default=S); ap.add_argument("--jobmods", default=os.path.join(S, "jobmods"))
ap.add_argument("--plain", default=os.path.join(ROOT, "work", "port", "spu_plain")); a = ap.parse_args()
extras = json.load(open(os.path.join(ROOT, "tools", "inf1_jobmod_extras.json")))
env = dict(os.environ, PS3RECOMP=os.path.join(ROOT, "engine"), PYTHONUTF8="1", SPU_LIFT_MERGE_CHUNKS="0", SPU_LIFT_CONST_BI="0",
           SPU_LIFT_DSE="0", SPU_LIFT_SPEC_FLOAT="0", SPU_LIFT_LEAN_FLOAT="0")
env.pop("SPU_NATIVE_FILE", None)
def one(m):
    p = os.path.join(a.spu, m, "spu_recomp.c")
    if "/* spu_regions */" in open(p, encoding="utf-8").read(): raise SystemExit(m + ": has region gates already, lift it first")
    subprocess.run([sys.executable, os.path.join(ROOT, "work", "port", "tools", "relift_jobmod.py"), m, "--extra", ",".join(extras.get(m, [])),
                    "--jobmods", a.jobmods, "--out", a.plain], env=env, check=True, stdout=subprocess.DEVNULL)
    os.makedirs(os.path.join(a.spu, "rg_" + m), exist_ok=True)
    r = subprocess.run([sys.executable, os.path.join(ROOT, "engine", "tools", "spu_regions.py"), a.plain, a.spu,
                    os.path.join(ROOT, "base", "infamous1", "natives_spu", "natives.txt"), m + ":" + MODULES[m]], env=env, check=True, capture_output=True, text=True)
    return r.stdout.strip()[:110]
shutil.copytree(a.jobmods, os.path.join(a.plain, "jobmods"), dirs_exist_ok=True)   # the generator reads the images (tables, return points)
for m in MODULES:
    if not os.path.isfile(os.path.join(a.plain, "jobmods", m + ".bin")): raise SystemExit("no image of " + m)
img = os.path.join(a.plain, "images"); shutil.rmtree(img, ignore_errors=True); os.makedirs(img)
for m in IMAGES:
    if "/* spu_regions */" in open(os.path.join(a.spu, m, "spu_recomp.c"), encoding="utf-8").read(): raise SystemExit(m + ": has region gates already, lift it first")
    shutil.copy(os.path.join(os.path.dirname(os.path.abspath(a.jobmods)), "images", m + ".elf"), img)
ie = json.load(open(os.path.join(ROOT, "tools", "inf1_spuimage_extras.json")))
subprocess.run([sys.executable, os.path.join(ROOT, "engine", "tools", "build_spu_workloads.py"), "--images", img, "--lifted", a.plain, "--relift",
                "--out", os.path.join(a.plain, "images_register.c"), "--lift-arg=--return-entries"] +
               [x for m in IMAGES if m in ie for x in ("--extra-funcs", m + "=" + ",".join(ie[m]))], env=env, check=True, stdout=subprocess.DEVNULL)
def one_image(m):
    os.makedirs(os.path.join(a.spu, "rg_" + m), exist_ok=True)
    return subprocess.run([sys.executable, os.path.join(ROOT, "engine", "tools", "spu_regions.py"), a.plain, a.spu,
                    os.path.join(ROOT, "base", "infamous1", "natives_spu", "natives.txt"), m + ":round:inline"], env=env, check=True, capture_output=True, text=True).stdout.strip()[:110]
with ThreadPoolExecutor(6) as ex:
    for l in ex.map(one, MODULES): print("  " + l)
    for l in ex.map(one_image, IMAGES): print("  " + l)
