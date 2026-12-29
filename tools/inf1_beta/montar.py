# -*- coding: utf-8 -*-
"""montar.py [destino]: monta o pacote da beta. NADA do jogo entra, fora o logotipo do ícone: nem executável, nem código traduzido, nem firmware."""
import sys; sys.path.insert(0, __import__("os").path.dirname(__import__("os").path.abspath(__file__)))
import glob, os, re, shutil, subprocess, sys, zipfile
R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))); H = os.path.dirname(os.path.abspath(__file__))
B = os.environ.get("INF1_BETA") or os.path.join(os.path.dirname(R), "beta"); D = os.path.abspath(sys.argv[1]) if len(sys.argv) > 1 else os.path.join(B, "inFamous1-beta"); A = os.path.join(D, "app")
LLVM = os.environ.get("PORT_LLVM") or r"C:\Program Files\LLVM"
def perfil(*op): return next(p for p in op if os.path.isfile(p))
if os.path.exists(os.path.join(D, "app", "install.json")) or os.path.exists(os.path.join(A, "work")): sys.exit("destino já instalado: use outra pasta")
def tree(rel, *skip):
    for r, ds, fs in os.walk(os.path.join(R, rel)):
        rr = os.path.relpath(r, R).replace("\\", "/"); ds[:] = [d for d in ds if d != "__pycache__" and not d.startswith(".git") and (rr + "/" + d) not in skip]
        for f in fs:
            if re.search(r"\.(bak\w*|pyc|obj|pdb)$|\.bak", f) or (rr + "/" + f) in skip: continue
            d = os.path.join(A, rr); os.makedirs(d, exist_ok=True); shutil.copy2(os.path.join(r, f), d)
tree("engine", "engine/tests", "engine/docs", "engine/scratch", "engine/templates", "engine/packaging", "engine/runtime/spu/tests", "engine/runtime/ppu/tests", "engine/libs/video/tests", "engine/libs/system/tests", "engine/libs/network/tests", "engine/tools/tests")
for r in ("base/infamous1", "patches", "port_src", "cheats"): tree(r)
os.makedirs(os.path.join(A, "tools"), exist_ok=True)
for f in "rebuild_inf1 build_module port_paths ps3tool sony_files apply_patch vsenv inf1_regions build_errors engine_fresh".split(): shutil.copy2(os.path.join(R, "tools", f + ".py"), os.path.join(A, "tools"))
for f in glob.glob(os.path.join(R, "tools", "inf1_*.json")) + [os.path.join(R, "tools", "spu_patches.txt")]:
    if os.path.isfile(f): shutil.copy2(f, os.path.join(A, "tools"))
shutil.copy2(os.path.join(R, "LICENSE"), A); shutil.copy2(os.path.join(H, "instalar.py"), A)
os.makedirs(os.path.join(A, "bin"), exist_ok=True); E = os.path.join(R, "work", "port", "build")
for f in "Infamous2Recomp.exe SDL2.dll nvngx_dlss.dll nvngx_dlss_LICENSE.txt amd_fidelityfx_loader_vk.dll amd_fidelityfx_upscaler_vk.dll amd_fidelityfx_framegeneration_vk.dll amd_fidelityfx_LICENSE.md".split(): shutil.copy2(os.path.join(E, f), os.path.join(A, "bin"))
shutil.copy2(os.path.join(R, "work", "port", os.environ.get("ENG", "build-eng-lto9"), "Infamous2Recomp.exe"), os.path.join(A, "bin"))   # o motor com os consertos de 29/12
import exe_beta
exe_beta.patch(os.path.join(A, "bin", "Infamous2Recomp.exe"), os.path.join(H, "logo_jogo.ico"))
os.makedirs(os.path.join(A, "profile"), exist_ok=True); shutil.copy2(perfil(os.path.join(R, "work", "inf1", "regions", "rg12.profdata"), os.path.join(R, "perfil", "jogo.profdata")), os.path.join(A, "profile", "inf1.profdata"))
py = os.path.join(A, "python"); zipfile.ZipFile(os.path.join(B, "downloads", "python-3.12.8-embed-amd64.zip")).extractall(py)
for w in glob.glob(os.path.join(B, "downloads", "pycryptodome-*.whl")):
    z = zipfile.ZipFile(w); z.extractall(py, [n for n in z.namelist() if not n.startswith("Crypto/SelfTest")])
os.makedirs(os.path.join(A, "llvm", "bin"), exist_ok=True)
for f in ("clang-cl.exe", "lld-link.exe", "llvm-profdata.exe"): shutil.copy2(os.path.join(LLVM, "bin", f), os.path.join(A, "llvm", "bin"))
v = os.listdir(os.path.join(LLVM, "lib", "clang"))[0]; shutil.copytree(os.path.join(LLVM, "lib", "clang", v, "include"), os.path.join(A, "llvm", "lib", "clang", v, "include"), dirs_exist_ok=True)
bi = os.path.join(LLVM, "lib", "clang", v, "lib", "windows", "clang_rt.builtins-x86_64.lib")
if os.path.isfile(bi): os.makedirs(os.path.join(A, "llvm", "lib", "clang", v, "lib", "windows"), exist_ok=True); shutil.copy2(bi, os.path.join(A, "llvm", "lib", "clang", v, "lib", "windows"))
shutil.copy2(os.path.join(B, "downloads", "LLVM-LICENSE.TXT"), os.path.join(A, "llvm"))
for f in ("LEIA-ME.txt",): shutil.copy2(os.path.join(H, f), D)
subprocess.check_call([os.path.join(os.environ["WINDIR"], r"Microsoft.NET\Framework64\v4.0.30319\csc.exe"), "/nologo", "/codepage:65001", "/optimize+", "/target:winexe", "/platform:x64", "/win32icon:logo_jogo.ico", "/win32manifest:launcher.manifest",
    "/resource:logo_jogo.png,logo.png", "/r:System.IO.Compression.dll", "/r:System.IO.Compression.FileSystem.dll", "/r:System.Web.Extensions.dll", "/r:Microsoft.CSharp.dll", "/out:" + os.path.join(D, "inFamous 1.exe"), "Launcher.cs"], cwd=H)
# nada pessoal e nada do jogo
bad = []; fold = lambda p: rb"[\\/]+".join(re.escape(x.encode("utf-8")) for x in re.split(r"[\\/]+", p)); mine = re.compile(b"|".join(fold(p) for p in (os.path.expanduser("~"), os.path.dirname(R))), re.I)   # as pastas de quem compilou
for r, _, fs in os.walk(D):
    for f in fs:
        p = os.path.join(r, f)
        if re.search(r"(?i)eboot(?!_jobmods\.py$)|\.sprx$|\.prx$|\.self$|infamous2game|ppu_recomp_|spu_recomp\.c$", f): bad.append("DO JOGO? " + p)
        if mine.search(open(p, "rb").read()): bad.append("PESSOAL: " + p)
n = sum(len(fs) for _, _, fs in os.walk(D)); s = sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(D) for f in fs)
sys.stdout.reconfigure(encoding="utf-8")
print("%d arquivos, %.0f MB em %s" % (n, s / 1e6, D)); print("\n".join(bad) or "limpo: nada pessoal, nada do jogo")
