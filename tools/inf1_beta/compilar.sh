#!/bin/bash
# compilar.sh <saida.exe> [icone.ico]   (padrao: o logotipo do jogo, pedido do dono 29/12)
[ -n "$2" ] && ICO=$(cygpath -w "$2"); cd "$(dirname "$0")" && MSYS2_ARG_CONV_EXCL='*' /c/Windows/Microsoft.NET/Framework64/v4.0.30319/csc.exe /nologo /codepage:65001 /optimize+ /target:winexe /platform:x64 "/win32icon:${ICO:-logo_jogo.ico}" /win32manifest:launcher.manifest /resource:logo_jogo.png,logo.png /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll /r:System.Web.Extensions.dll /r:Microsoft.CSharp.dll "/out:$(cygpath -w "$1")" Launcher.cs
