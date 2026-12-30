"""compilar.py [saida.exe]: the launcher and setup window, with the C# compiler that comes with Windows."""
import os, subprocess, sys
H = os.path.dirname(os.path.abspath(__file__)); TESTE = "--teste" in sys.argv and not sys.argv.remove("--teste")   # updates come from a page of one's own (INF1_API, INF1_FROM, INF1_VER): never for a release
O = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(H, "..", "..", "work", "launcher", "inFamous 1.exe"))
os.makedirs(os.path.dirname(O), exist_ok=True)
sys.exit(subprocess.call([os.path.join(os.environ["WINDIR"], r"Microsoft.NET\Framework64\v4.0.30319\csc.exe"), "/nologo", "/codepage:65001", "/optimize+", "/target:winexe", "/platform:x64"] + (["/define:TESTE"] if TESTE else []) + ["/win32icon:logo_jogo.ico",
    "/win32manifest:launcher.manifest", "/resource:logo_jogo.png,logo.png", "/r:System.IO.Compression.dll", "/r:System.IO.Compression.FileSystem.dll", "/r:System.Web.Extensions.dll", "/r:Microsoft.CSharp.dll", "/out:" + O, "Launcher.cs"], cwd=H))
