# -*- coding: utf-8 -*-
"""compilar.py : baixa as dependências, compila o motor e o launcher e monta o Setup em saida/.   python compilar.py
Precisa de: Windows 10/11 64 bits, Python 3.10+, Visual Studio 2022 Build Tools (C++), CMake, Ninja e LLVM 23 (por causa dos perfis de otimização).
Cada download é conferido por SHA-256. O jogo não é usado aqui: a conversão dele acontece no Setup, no PC de quem instala."""
import hashlib, json, os, re, shutil, subprocess, sys, urllib.request
from concurrent.futures import ThreadPoolExecutor
R = os.path.dirname(os.path.abspath(__file__)); S = os.path.join(R, "saida"); T = os.path.join(R, "tools"); sys.path.insert(0, T); sys.stdout.reconfigure(encoding="utf-8", line_buffering=True)
import port_paths
def run(*c, **env): print(">", os.path.basename(c[0]), *[os.path.basename(x) for x in c[1:]]); subprocess.check_call(list(c), cwd=R, env=dict(os.environ, PYTHONUTF8="1", **env))
def sha(p): return hashlib.sha256(open(p, "rb").read()).hexdigest()
def baixar(j):
    rel, url, h = j; p = os.path.join(S if rel.startswith("downloads/") else R, rel)
    if os.path.isfile(p) and sha(p) == h: return
    b = urllib.request.urlopen(url, timeout=300).read()
    if hashlib.sha256(b).hexdigest() != h: raise SystemExit("SHA-256 diferente: " + url)
    os.makedirs(os.path.dirname(p), exist_ok=True); open(p, "wb").write(b)
def main():
    llvm = port_paths.get("llvm"); v = subprocess.check_output([os.path.join(llvm, "bin", "clang-cl.exe"), "--version"], text=True)
    if int(re.search(r"version (\d+)", v).group(1)) < 23: raise SystemExit("LLVM 23 ou mais novo é necessário; achei: " + v.splitlines()[0])
    print("1/4 dependências"); J = json.load(open(os.path.join(T, "inf1_beta", "deps_extra.json"), encoding="utf-8"))
    with ThreadPoolExecutor(6) as e: list(e.map(baixar, J))
    run("powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", os.path.join(T, "fetch_deps.ps1")); run(sys.executable, "-I", os.path.join(T, "build_deps.py"))
    print("2/4 motor"); B = os.path.join(R, "work", "port", "build"); V = os.path.join(R, "work", "venv")
    if not os.path.isfile(os.path.join(V, "Scripts", "python.exe")): run(sys.executable, "-m", "venv", "--without-pip", V)
    shutil.copytree(os.path.join(R, "cheats"), os.path.join(R, "work", "cheats"), dirs_exist_ok=True)
    run(sys.executable, "-I", os.path.join(T, "rebuild_inf1.py"), "--only", "port,engine", PORT_ENGINE_BUILD=B, PORT_ENGINE_LTO="thin", PORT_ENGINE_TUNE="znver1", PORT_ENGINE_PGO="use:" + os.path.join(R, "perfil", "motor.profdata"), PORT_JOBS=os.environ.get("PORT_JOBS") or str(max(2, (os.cpu_count() or 4) - 1)))
    print("3/4 pacote"); D = os.path.join(S, "inFamous1-beta")
    if os.path.exists(D): raise SystemExit("apague antes a pasta " + D)
    run(sys.executable, os.path.join(T, "inf1_beta", "montar.py"), D, INF1_BETA=S, PORT_LLVM=llvm, ENG="build")
    print("4/4 Setup"); run(sys.executable, os.path.join(T, "inf1_beta", "empacotar.py"), D, os.path.join(S, "inFamous 1 Beta Setup.exe")); print("PRONTO:", S)
if __name__ == "__main__": main()
