# tools\setup.ps1 and tools\setup_lib.ps1 with a made-up game, system software and RPCS3, and stand-ins for ps3tool and for the
# three Python tools that download and build. Nothing is downloaded, built or started, and all of it is in a temporary folder.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\tests\test_setup.ps1 [-Python <python.exe>] [-Part 1..7]
# -Part: only this one (three minutes for all of them one after the other; they do not touch each other, so they can run at the same time)
param([string]$Python = "", [int]$Part = 0)
$ErrorActionPreference = "Stop"
$tools = Split-Path -Parent $PSScriptRoot; $repo = Split-Path -Parent $tools
. (Join-Path $tools "setup_lib.ps1")
if (-not $Python) { $Python = (Get-Command python.exe -ErrorAction SilentlyContinue | Where-Object { $_.Source -notlike "*WindowsApps*" } | Select-Object -First 1).Source }
if (-not $Python) { throw "give -Python <python.exe>" }
$tmp = Join-Path ([IO.Path]::GetTempPath()) "s1$PID"
$links = @(Get-LinkFolders | ForEach-Object { $_; Split-Path -Parent $_ } | Where-Object { [IO.Directory]::Exists($_) })     # there before: they stay
$script:bad = 0; $script:done = 0
function Check([bool]$Ok, [string]$What) { $script:done++; if (-not $Ok) { $script:bad++; Write-Host "WRONG: $What" -ForegroundColor Red } }
function Test-Throws([scriptblock]$Do) { try { & $Do; "" } catch { $_.Exception.Message } }
function New-Folder([string]$P) { [void][IO.Directory]::CreateDirectory($P); $P }
function New-File([string]$P, [byte[]]$Bytes) { [void](New-Folder (Split-Path -Parent $P)); [IO.File]::WriteAllBytes($P, $Bytes) }
function New-Text([string]$P, [string]$Text) { New-File $P ([Text.Encoding]::UTF8.GetBytes($Text)) }
$arabic = -join ([char[]](0x0639, 0x0644, 0x064A)); $umlaut = [string][char]0xF6
$odd = "Spiele & [1] $umlaut $arabic"

function New-Sfo([string]$Id, [string]$Name) {     # two texts, as on a disc
    $keys = [Text.Encoding]::ASCII.GetBytes("TITLE`0TITLE_ID`0"); $a = [Text.Encoding]::UTF8.GetBytes("$Name`0"); $b = [Text.Encoding]::UTF8.GetBytes("$Id`0")
    $o = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $o
    foreach ($n in 0x46535000, 0x101, 52, (52 + $keys.Length), 2) { $w.Write([uint32]$n) }
    foreach ($e in @(0, $a.Length, 0), @(6, $b.Length, $a.Length)) { $w.Write([uint16]$e[0]); $w.Write([uint16]0x0204); foreach ($n in $e[1], $e[1], $e[2]) { $w.Write([uint32]$n) } }
    $w.Write($keys); $w.Write($a); $w.Write($b); $w.Flush()
    , $o.ToArray()
}
$program = [byte[]](0x7F, 0x45, 0x4C, 0x46) + [byte[]](1..60)      # what is in the made-up EBOOT.BIN
$locked = [byte[]](0x53, 0x43, 0x45, 0) + $program                 # "encrypted": four bytes before it
$archive = [Text.Encoding]::ASCII.GetBytes("PSAR0123")
$titleText = [IO.File]::ReadAllText((Join-Path $repo "titles\BCUS98119.json")) -replace '"bytes": \d+', '"bytes": 8' `
    -replace '"eboot_elf_sha256": "[0-9a-f]+"', "`"eboot_elf_sha256`": `"$(-join ([Security.Cryptography.SHA256]::Create().ComputeHash($program) | ForEach-Object { $_.ToString('x2') }))`""
$title = $titleText | ConvertFrom-Json

function New-Game([string]$At, [string]$Id = "BCUS98119") {
    New-File (Join-Path $At "PS3_GAME\PARAM.SFO") (New-Sfo $Id "inFamous")
    New-File (Join-Path $At "PS3_GAME\USRDIR\EBOOT.BIN") $locked
    foreach ($a in $title.archives) { New-File (Join-Path $At ("PS3_GAME\USRDIR\" + $a.path.Replace("/", "\"))) $archive }
    New-Text (Join-Path $At "PS3_GAME\USRDIR\sounds\a $umlaut.mp3") "sound"
    New-Text (Join-Path $At "PS3_DISC.SFB") "disc"
    New-Text (Join-Path $At "PS3_UPDATE\PS3UPDAT.PUP") "not needed"
    $At
}
$madeUp = Join-Path $PSScriptRoot "made_up.py"
# A copy of another edition (made_up.py, copy). $Program: "<content ID> " for one that needs its license, or a word for the stand-in of tools\edition.py
$content = "UP9000-NPUA80480_00-SOMETHING0000001"
function New-Copy([string]$At, [string]$Id = "BCES00220", [string]$Program = "", [string]$Name = "inFAMOUS", [string]$Category = "DG") {
    Invoke-Tool $Python @("-I", $madeUp, "copy", $At, $Id, $Name, $Category, "01.00", $Program)
}
function New-StoreCopy([string]$At) { New-Copy $At "NPUA80480" "$content " "inFAMOUS" "HG" }
function New-License([string]$At) { New-File $At ([Security.Cryptography.MD5]::Create().ComputeHash([Text.Encoding]::ASCII.GetBytes($content))) }
$stub = Join-Path (New-Folder $tmp) "stub.exe"
Add-Type -OutputAssembly $stub -OutputType WindowsApplication -TypeDefinition @'
using System; using System.IO;
class Stub { static int Main(string[] a) {
    if (a.Length != 3 || a[0] != "--headless" || a[1] != "--decrypt") return 1;
    byte[] b = File.ReadAllBytes(a[2]); byte[] o = new byte[b.Length - 4]; Array.Copy(b, 4, o, 0, o.Length);
    File.WriteAllBytes(Path.ChangeExtension(a[2], a[2].EndsWith(".sprx") ? ".prx" : ".elf"), o); return 0; } }
'@
function New-Rpcs3([string]$At, [string]$Version = "") {      # (tests\made_up.py has the same modules in its system software)
    New-File (Join-Path $At "rpcs3.exe") ([IO.File]::ReadAllBytes($stub))
    foreach ($m in "liblv2", "libsre", "libsysmodule") { New-File (Join-Path $At "dev_flash\sys\external\$m.sprx") ($locked[0..7] + [Text.Encoding]::ASCII.GetBytes("$m$Version")) }
    New-Text (Join-Path $At "dev_hdd0\game\BCUS98119\USRDIR\ne.bv") "BVER"; New-Text (Join-Path $At "dev_hdd0\game\BCUS98119\USRDIR\movies\tv\x.bik") "film"
    $At
}
# the port's folder: the real scripts, and stand-ins that write down how they were called
function New-Port([string]$At) {
    foreach ($f in "Setup.cmd", "tools\setup.ps1", "tools\setup_lib.ps1", "tools\start_game.ps1", "tools\player_text.ps1", "tools\safe_paths.ps1", "tools\player_saves.ps1", "tools\port_paths.py", "tools\upscalers.json", "tools\sony_files.py", "tools\game_image.py", "tools\game_copy.py", "RecompLauncher.cmd", "tools\recomplauncher.ps1") { New-File (Join-Path $At $f) ([IO.File]::ReadAllBytes((Join-Path $repo $f))) }
    New-Text (Join-Path $At "titles\BCUS98119.json") $titleText
    New-Text (Join-Path $At "ready\engine\InfamousRecomp.exe") "engine"; New-Text (Join-Path $At "ready\llvm\bin\clang.exe") "clang"
    New-Text (Join-Path $At "ready\files.json") '{"engine_from": "x", "files": {"engine/InfamousRecomp.exe": [6, "x"], "llvm/bin/clang.exe": [5, "x"]}}'
    $head = "import os, sys`nroot = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))`nopen(os.path.join(root, 'work', 'calls.txt'), 'a', encoding='utf-8').write(' '.join([os.path.basename(__file__)] + sys.argv[1:]) + ' in ' + root + '\n')`n"
    # the real module, which others use, but its own work is the stand-in; and no waiting for servers that are not there
    $fetch = [IO.File]::ReadAllText((Join-Path $repo "tools\fetch_tools.py")).Replace("tries=6, wait=3", "tries=1, wait=0")
    New-Text (Join-Path $At "tools\fetch_tools.py") ($fetch.Substring(0, $fetch.IndexOf('if __name__ == "__main__":')) + "if __name__ == '__main__':`n    " + ($head.Trim() -replace "`n", "`n    ") + "`n    print('progress: 50%')`n")
    New-Text (Join-Path $At "tools\build_deps.py") $head
    New-Text (Join-Path $At "tools\rebuild.py") ($head + @'
step = sys.argv[-1]
stop = os.path.join(root, "work", "stop.txt")
if os.path.isfile(stop) and open(stop).read().strip() == step:
    os.remove(stop)
    sys.exit("STOPPED: made up")
if "--title-file" in sys.argv:       # (each step finds the edition's places again, and writes this file)
    import json, subprocess
    f = sys.argv[sys.argv.index("--title-file") + 1]
    subprocess.run([sys.executable, "-I", os.path.join(root, "tools", "edition.py"), "--elf", os.path.join(root, "eboot", "EBOOT.elf"), "--title-id", json.load(open(f))["title_id"], "--out", os.path.dirname(f)], check=True)
if step == "inputs":
    assert open(os.path.join(root, "eboot", "EBOOT.elf"), "rb").read(4) == b"\x7fELF"
b = os.path.join(root, "work", "port", "build")
os.makedirs(b, exist_ok=True)
for n in {"engine": ["InfamousRecomp.exe", "SDL3.dll"], "module": ["InfamousGame.dll"]}.get(step, []):
    open(os.path.join(b, n), "w").close()
'@)
    Invoke-Tool $Python @("-I", $madeUp, "port", $At)
    $At
}
# -Cmd: through Setup.cmd; -Launcher: through RecompLauncher.cmd
function Start-Setup([string]$At, [string[]]$More, [switch]$Cmd, [switch]$Launcher, [hashtable]$Set = @{}) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    if ($Cmd -or $Launcher) { $psi.FileName = Join-Path $env:SystemRoot "System32\cmd.exe"; $psi.Arguments = '/d /v:off /s /c ""%T_CMD%" ' + (($More | ForEach-Object { ConvertTo-Argument $_ }) -join " ") + '"'; $psi.EnvironmentVariables["T_CMD"] = Join-Path $At $(if ($Launcher) { "RecompLauncher.cmd" } else { "Setup.cmd" }) }
    else {
        $psi.FileName = Join-Path $env:SystemRoot "System32\WindowsPowerShell\v1.0\powershell.exe"
        $psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -File " + ((@(Join-Path $At "tools\setup.ps1") + $More | ForEach-Object { ConvertTo-Argument $_ }) -join " ")
    }
    $psi.EnvironmentVariables["APPDATA"] = New-Folder (Join-Path $tmp "a")            # (its last step uses the player's folders)
    $psi.EnvironmentVariables["LOCALAPPDATA"] = New-Folder (Join-Path $tmp "l"); $psi.EnvironmentVariables["ProgramData"] = New-Folder (Join-Path $tmp "d")
    $psi.EnvironmentVariables["PORT_PYTHON"] = $Python
    foreach ($k in $Set.Keys) { $psi.EnvironmentVariables[$k] = $Set[$k] }
    $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
    $psi.RedirectStandardInput = $true; $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    $p = [Diagnostics.Process]::Start($psi); $p.StandardInput.Close()
    $e = $p.StandardError.ReadToEndAsync(); $o = $p.StandardOutput.ReadToEnd(); $p.WaitForExit()
    $calls = Join-Path $At "work\calls.txt"
    $c = @(if ([IO.File]::Exists($calls)) { [IO.File]::ReadAllLines($calls); [IO.File]::Delete($calls) })
    [pscustomobject]@{ Code = $p.ExitCode; Text = $o + $e.Result; Calls = $c; Steps = @($c | ForEach-Object { if ($_ -match '--only (\w+)') { $Matches[1] } }) -join " " }
}
$all = "inputs ppu firmware spu jobs engine module"
function Start-Launcher([string]$At, [string[]]$More) {
    if (-not [IO.File]::Exists((Join-Path $At "port-version.txt"))) { New-Text (Join-Path $At "port-version.txt") "Release v0`r`nsomebody/port 1`r`n"; New-Text (Join-Path $At "engine\CMakeLists.txt") "x" }
    $r = Start-Setup $At (@("--prepare") + $More) -Launcher -Set @{ RECOMPLAUNCHER = "1"; RECOMPLAUNCHER_DATA = (Join-Path $At "recompdata") }
    $far = @([regex]::Matches($r.Text, '(?m)^progress (\d(?:\.\d+)?) ') | ForEach-Object { [double]::Parse($_.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture) })
    $r | Add-Member Forward ($far.Count -and -not @(for ($i = 1; $i -lt $far.Count; $i++) { if ($far[$i] -lt $far[$i - 1]) { $i } }).Count)
    $r | Add-Member Built ([IO.File]::Exists((Join-Path $At "work\launcher-built-with.txt"))) -PassThru
}

try {
    if ($Part -in 0, 1) {
    # 1. from nothing to a built game, in folders with plain and odd names, without an RPCS3
    foreach ($name in "plain", $odd) {
        $at = New-Port (Join-Path $tmp "p\$name\port"); $g = New-Game (Join-Path $tmp "p\$name\my game")
        $r = Start-Setup $at @("-Game", $g, "-CheckOnly")
        Check ($r.Code -eq 0 -and -not $r.Calls.Count -and -not [IO.Directory]::Exists((Join-Path $at "game"))) "-CheckOnly changes nothing ('$name'): $($r.Text)"
        $r = Start-Setup $at @("-Game", $g)
        Check ($r.Code -eq 0 -and $r.Steps -eq $all) "a whole run ('$name'): $($r.Steps) $($r.Text)"
        Check (-not @($r.Calls | Where-Object { $_ -match '^(fetch_tools|build_deps)' }).Count -and $r.Text -notmatch 'Microsoft|license') "no build tools, no license of anybody ('$name'): $($r.Calls)"
        Check ($r.Text -notmatch 'RPCS3') "nothing asks for an RPCS3 ('$name'): $($r.Text)"
        Check (-not @($r.Calls | Where-Object { ($_ -split ' in ', 2)[1] -match '[^A-Za-z0-9 _.\-\\():~]' }).Count) "the tools get a plain folder name ('$name'): $($r.Calls[0])"
        Check ((Get-FileSha (Join-Path $at "eboot\EBOOT.elf")) -eq $title.eboot_elf_sha256) "the program is decrypted ('$name')"
        Check ([IO.File]::ReadAllText((Join-Path $at "firmware\libsre.prx")).EndsWith("ELFlibsre") -and @([IO.Directory]::GetFiles((Join-Path $at "firmware"))).Count -eq 3) "three modules of the system software ('$name')"
        Check ([IO.File]::Exists((Join-Path $at "Sony files\my download.bin"))) "the player's own download stays ('$name')"
        Check ([IO.File]::Exists((Join-Path $at "game\disc\PS3_GAME\USRDIR\sounds\a $umlaut.mp3")) -and -not [IO.Directory]::Exists((Join-Path $at "game\disc\PS3_UPDATE"))) "the game is copied, without the console's update ('$name')"
        Check ([IO.File]::Exists((Join-Path $g "PS3_GAME\USRDIR\EBOOT.BIN")) -and @([IO.Directory]::GetFiles($g, "*", "AllDirectories")).Count -eq 7) "the player's game is as it was ('$name')"

        # the same from a disc image, as it is and encrypted
        $iso = Join-Path $tmp "p\$name\my image.iso"; $dkey = Join-Path $tmp "p\$name\my image.dkey"
        Invoke-Tool $Python @("-I", $madeUp, "iso", $g, $iso)
        $at2 = New-Port (Join-Path $tmp "p\$name\port2"); $r = Start-Setup $at2 @("-Game", $iso)
        Check ($r.Code -eq 0 -and $r.Steps -eq $all) "from a disc image ('$name'): $($r.Steps) $($r.Text)"
        function Get-Names([string]$In) { @(Get-Files (Join-Path $In "game\disc") "." "" | Where-Object { $_ } | ForEach-Object { "$($_.File.Name) $(Get-FileSha $_.File.FullName)" } | Sort-Object) -join "`n" }
        Check ((Get-Names $at2) -eq (Get-Names $at)) "the image gives the same files as the folder ('$name'): $(Get-Names $at2)"
        Invoke-Tool $Python @("-I", $madeUp, "iso", $g, $iso, "--key", "77")
        $at2 = New-Port (Join-Path $tmp "p\$name\port3"); $r = Start-Setup $at2 @("-Game", $iso)
        Check ($r.Code -eq 1 -and $r.Text -match 'The port has no keys' -and -not [IO.Directory]::Exists((Join-Path $at2 "game"))) "an encrypted image without its key ('$name'): $($r.Text)"
        New-Text $dkey "78"; $r = Start-Setup $at2 @("-Game", $iso)
        Check ($r.Code -eq 1 -and $r.Text -match 'not the one of this disc' -and -not $r.Calls.Count) "with a wrong key ('$name'): $($r.Text)"
        [IO.File]::Delete($dkey); $other = Join-Path $tmp "p\$name\another.key"; New-Text $other "77"
        New-Text (Join-Path $at2 "work\stop.txt") "ppu"; $r = Start-Setup $at2 @("-Game", $iso, "-DiscKey", $other)
        Check ($r.Code -eq 1 -and (Get-Names $at2) -eq (Get-Names $at)) "with the right one ('$name'): $($r.Text)"
        [IO.File]::Delete((Join-Path $at2 "game\disc\PS3_GAME\PARAM.SFO")); $r = Start-Setup $at2 @()
        Check ($r.Code -eq 0 -and $r.Steps -eq $all -and (Get-Names $at2) -eq (Get-Names $at)) "and it goes on with image and key ('$name'): $($r.Text)"
    }

    }
    if ($Part -in 0, 2) {
    # 2. with an RPCS3: what it has is used, and it stands in for what cannot be had
    function New-Alone([string]$P) { $x = New-Port $P; [IO.Directory]::Delete((Join-Path $x "Sony files"), $true); $x }
    $g = New-Game (Join-Path $tmp "o\game"); $rp = New-Rpcs3 (Join-Path $tmp "o\RPCS3")
    $at = New-Alone (Join-Path $tmp "o\port"); $r = Start-Setup $at @("-Game", $g, "-Rpcs3", $rp)
    Check ($r.Code -eq 0 -and $r.Text -notmatch 'another system software' -and @(Get-ChildItem -LiteralPath (Join-Path $at "firmware")).Count -eq 3) "RPCS3's modules are used: $($r.Text)"
    Check ([IO.File]::Exists((Join-Path $at "game\dev_hdd0\game\BCUS98119\USRDIR\ne.bv"))) "and what the game has installed in it"
    Check ((Get-Config $at).rpcs3 -eq $rp) "its folder is kept for the saves"
    $at = New-Alone (Join-Path $tmp "o\port2"); [IO.File]::Delete((Join-Path $at "tools-cache\ps3tool.py")); $r = Start-Setup $at @("-Game", $g, "-Rpcs3", $rp)
    Check ($r.Code -eq 0 -and $r.Steps -eq $all) "RPCS3 decrypts when ps3tool cannot be had: $($r.Text)"
    $old = New-Rpcs3 (Join-Path $tmp "o\old") "-4.80"
    $at = New-Alone (Join-Path $tmp "o\port3"); $r = Start-Setup $at @("-Game", $g, "-Rpcs3", $old)
    Check ($r.Code -eq 0 -and $r.Text -match 'could not be downloaded' -and $r.Text -match 'libsre: of another system software' -and @(Get-ChildItem -LiteralPath (Join-Path $at "firmware")).Count -eq 3) "modules of another version, when nothing else can be had: $($r.Text)"
    $at = New-Port (Join-Path $tmp "o\port4"); $r = Start-Setup $at @("-Game", $g, "-Rpcs3", $old)
    Check ($r.Code -eq 0 -and $r.Text -match 'libsre: right') "but the right ones go before them: $($r.Text)"
    $at = New-Alone (Join-Path $tmp "o\port5"); $r = Start-Setup $at @("-Game", $g)
    Check ($r.Code -eq 1 -and $r.Text -match 'still missing' -and $r.Text -match 'PS3UPDAT\.PUP' -and $r.Text -notmatch 'CategoryInfo|line:\d') "without the system software Setup says how to get it: $($r.Text)"
    New-File (Join-Path $at "Sony files\x") ([IO.File]::ReadAllBytes((Join-Path $tmp "o\port4\Sony files\my download.bin"))); $r = Start-Setup $at @()
    Check ($r.Code -eq 0 -and $r.Steps -eq $all) "and goes on when it is there: $($r.Text)"

    }
    if ($Part -in 0, 3) {
    # 3. broken off, and gone on with
    $at = New-Port (Join-Path $tmp "r\port"); $g = New-Game (Join-Path $tmp "r\game"); $rp = New-Rpcs3 (Join-Path $tmp "r\rpcs3")
    New-Text (Join-Path $at "work\stop.txt") "spu"
    $r = Start-Setup $at @("-Game", $g, "-Rpcs3", $rp)
    Check ($r.Code -eq 1 -and $r.Text -match 'made up' -and $r.Text -notmatch 'CategoryInfo|line:\d') "a step that fails is named: $($r.Text)"
    [IO.File]::Delete((Join-Path $at "game\disc\PS3_GAME\PARAM.SFO"))                 # as if the copy had been cut off, too
    $r = Start-Setup $at @()
    Check ($r.Code -eq 0 -and $r.Steps -eq "inputs spu jobs engine module") "the next start goes on there, with the same game: $($r.Steps) $($r.Text)"
    $r = Start-Setup $at @()
    Check ($r.Code -eq 0 -and $r.Steps -eq "inputs engine module") "a third start only looks for changes: $($r.Steps)"
    New-Text (Join-Path $at "work\stop.txt") "engine"
    $r = Start-Setup $at @()
    Check ($r.Code -eq 0 -and $r.Steps -eq "inputs engine engine module" -and $r.Text -match 'once more') "a compile that something held up gets a second chance: $($r.Steps) $($r.Text)"
    Check ([IO.File]::Exists((Join-Path $at "work\logs\setup-before.log"))) "the log of the start before is kept"
    New-Text (Join-Path $at "titles\BCUS98119.hooks.txt") "changed"
    $r = Start-Setup $at @(); Check ($r.Steps -eq $all) "another version of the port translates anew: $($r.Steps)"
    $r = Start-Setup $at @("-Game", $g, "-LinkGame") ; Check ($r.Code -eq 1 -and $r.Text -match 'no link can take its place') "-LinkGame does not delete a copy: $($r.Text)"
    $at = New-Port (Join-Path $tmp "r\port2")
    $r = Start-Setup $at @("-Game", (Join-Path $g "PS3_GAME"), "-Rpcs3", $rp, "-LinkGame"); Check ($r.Code -eq 0 -and (Test-Junction (Join-Path $at "game\disc"))) "-LinkGame: $($r.Text)"
    Remove-Junction (Join-Path $at "game\disc"); Check ([IO.File]::Exists((Join-Path $g "PS3_GAME\PARAM.SFO"))) "taking the link away leaves the game"
    New-Text (Join-Path $rp "config\games.yml") "BCES00001: X:/other/`nBCUS98119: $($g.Replace('\', '/'))/`n"
    $at = New-Port (Join-Path $tmp "r\port3"); $r = Start-Setup $at @("-Rpcs3", $rp, "-Answer", "yes") -Cmd; Check ($r.Code -eq 0 -and $r.Steps -eq $all) "the game from RPCS3's list, through Setup.cmd: $($r.Text)"

    }
    if ($Part -in 0, 4) {
    # 4. what cannot work is said before anything is copied
    $at = New-Port (Join-Path $tmp "m\ready"); $g = New-Game (Join-Path $tmp "m\ready game")
    [IO.File]::Delete((Join-Path $at "ready\llvm\bin\clang.exe")); $r = Start-Setup $at @("-Game", $g)
    Check ($r.Code -eq 1 -and $r.Text -match 'ready\\llvm\\bin\\clang\.exe' -and $r.Text -match 'antivirus' -and -not $r.Calls.Count) "a part that somebody took away: $($r.Text)"
    New-Text (Join-Path $at "ready\llvm\bin\clang.exe") "cla"; $r = Start-Launcher $at @("--game=$g"); Check ($r.Code -eq 83 -and -not $r.Calls.Count) "one that is cut short, for the launcher: $($r.Code) $($r.Text)"
    [IO.Directory]::Delete((Join-Path $at "ready"), $true); $r = Start-Setup $at @("-Game", $g)
    Check ($r.Code -eq 1 -and $r.Text -match 'only the port.s source code' -and $r.Text -match 'Windows-x64\.zip' -and -not $r.Calls.Count) "the sources alone: $($r.Text)"
    $r = Start-Setup $at @("-Game", $g, "-FromSource"); Check ($r.Code -eq 1 -and $r.Text -match 'Without them the game cannot be compiled here' -and -not $r.Calls.Count) "who compiles the engine is asked for the license: $($r.Text)"
    $r = Start-Setup $at @("-Game", $g, "-FromSource", "-AcceptMsvcLicense", "-Upscalers", "dlss")
    Check ($r.Code -eq 0 -and $r.Steps -eq $all -and @($r.Calls | Where-Object { $_ -match '^fetch_tools.py --accept-msvc-license --upscalers dlss in|^build_deps.py' }).Count -eq 2) "and gets the build tools: $($r.Calls) $($r.Text)"
    $at = New-Port (Join-Path $tmp "m\port"); $rp = New-Rpcs3 (Join-Path $tmp "m\rpcs3")
    function Test-Refused([string]$What, [string]$Expect, [string[]]$With) {
        $r = Start-Setup $at $With
        Check ($r.Code -eq 1 -and $r.Text -match $Expect -and -not $r.Calls.Count -and -not [IO.Directory]::Exists((Join-Path $at "game")) -and $r.Text -notmatch 'CategoryInfo|line:\d') "${What}: $($r.Text)"
    }
    Test-Refused "nobody chooses a game" 'No game was chosen' @()
    Test-Refused "a folder without a game" 'no game in' @("-Game", (New-Folder (Join-Path $tmp "m\empty")))
    $g = Join-Path $tmp "m\eu"; New-Copy (Join-Path $g "PS3_GAME") -Program "MADE-UP-UNKNOWN"
    Test-Refused "an edition that does not work yet" 'European disc 01\.00 \(BCES00220\)[\s\S]*not work with this one yet[\s\S]*report\.txt' @("-Game", $g, "-Rpcs3", $rp)
    Check (-not [IO.File]::Exists((Join-Path $at "work\edition\title.json")) -and -not [IO.Directory]::Exists((Join-Path $at "game\disc"))) "nothing is left of it that could be built"
    $l = [IO.File]::ReadAllText((Join-Path $at "work\logs\setup.log"))
    Check ($l -match '(?m)^  made up\r?$' -and $l -match '(?m)^  processor: \w' -and $l -match '(?m)^  port: ' -and $l -match 'started with: .*-Game') "what did not fit and what PC it is are in the log: $l"
    New-Copy (Join-Path $tmp "m\two\PS3_GAME") "BCES01143" -Name "inFAMOUS 2"; Test-Refused "another game of the series" 'inFAMOUS 2 \(BCES01143\)[\s\S]*first inFAMOUS' @("-Game", (Join-Path $tmp "m\two"))
    $g = Join-Path $tmp "m\store\NPUA80480"; New-StoreCopy $g
    Test-Refused "a copy from the store without its license" "PlayStation Store[\s\S]*$content\.rap" @("-Game", $g)
    Test-Refused "its folder USRDIR" 'PlayStation Store' @("-Game", (Join-Path $g "USRDIR"))
    New-Text (Join-Path $tmp "m\x.dkey") "77"; Test-Refused "a disc's key for it" 'no license of the PlayStation Store' @("-Game", $g, "-DiscKey", (Join-Path $tmp "m\x.dkey"))
    New-License (Join-Path $tmp "m\my.rap"); Test-Refused "a link to it" 'for a copy of the disc in a folder' @("-Game", $g, "-DiscKey", (Join-Path $tmp "m\my.rap"), "-LinkGame")
    $g = New-Game (Join-Path $tmp "m\named"); [IO.Directory]::Move((Join-Path $g "PS3_GAME"), (Join-Path $g "my game")); Test-Refused "PS3_GAME under another name" 'its folder is named PS3_GAME' @("-Game", $g)
    New-Text (Join-Path $tmp "m\images\a.iso") "x"; Test-Refused "the folder of an image" 'choose the \.iso file itself' @("-Game", (Join-Path $tmp "m\images"))
    $g = New-Game (Join-Path $tmp "m\cloud")
    $r = Start-Setup $at @("-Game", $g) -Set @{ OneDrive = (Join-Path $tmp "m") }; Check ($r.Code -eq 1 -and $r.Text -match 'out of OneDrive' -and -not [IO.Directory]::Exists((Join-Path $at "game"))) "in OneDrive: $($r.Text)"
    $r = Start-Setup $at @("-Game", $g, "-Answer", "yes", "-CheckOnly") -Set @{ OneDrive = (Join-Path $tmp "m") }; Check ($r.Code -eq 0) "in OneDrive because the player wants it: $($r.Text)"
    $g = New-Game (Join-Path $tmp "m\enc"); New-File (Join-Path $g ("PS3_GAME\USRDIR\" + $title.archives[0].path.Replace("/", "\"))) ([byte[]](1..8)); Test-Refused "an encrypted copy" 'encrypted' @("-Game", $g, "-Rpcs3", $rp)
    $g = New-Game (Join-Path $tmp "m\cut"); New-File (Join-Path $g ("PS3_GAME\USRDIR\" + $title.archives[1].path.Replace("/", "\"))) ([byte[]]$archive[0..5]); Test-Refused "a copy that was cut off" 'not whole' @("-Game", $g, "-Rpcs3", $rp)
    New-Text (Join-Path $tmp "m\game.iso") "x"; Test-Refused "a file that is no disc image" 'not a disc image' @("-Game", (Join-Path $tmp "m\game.iso"))
    Invoke-Tool $Python @("-I", $madeUp, "iso", (Join-Path $tmp "m\two"), (Join-Path $tmp "m\two.iso")); Test-Refused "an image of another game" 'first inFAMOUS' @("-Game", (Join-Path $tmp "m\two.iso"))
    $g = New-Game (Join-Path $tmp "m\good")
    New-File (Join-Path $g "PS3_GAME\USRDIR\EBOOT.BIN") ($locked + [Text.Encoding]::ASCII.GetBytes("MADE-UP-UNKNOWN"))
    $r = Start-Setup $at @("-Game", $g, "-Rpcs3", $rp); Check ($r.Code -eq 1 -and $r.Text -match 'US disc[\s\S]*not work with this one yet' -and -not [IO.File]::Exists((Join-Path $at "eboot\EBOOT.elf"))) "a changed program: $($r.Text)"

    }
    if ($Part -in 0, 5) {
    # 5. RecompLauncher's way: no window, no questions, its own lines and codes
    $at = New-Port (Join-Path $tmp "l\$odd\port"); $g = New-Game (Join-Path $tmp "l\$odd\my game"); $data = Join-Path $at "recompdata"
    $r = Start-Launcher $at @("--game=$g")
    Check ($r.Code -eq 0 -and $r.Steps -eq $all -and $r.Built -and $r.Forward -and $r.Text -match '(?m)^progress 0\.000 ' -and $r.Text -match '(?m)^progress 1\.000 Ready to play') "the launcher's setup step: $($r.Steps) $($r.Text)"
    Check ([IO.Directory]::Exists((Join-Path $data "gamedata")) -or [IO.File]::Exists((Join-Path $data "logs\start.log"))) "the player's files are in the launcher's folder: $(@(Get-ChildItem -LiteralPath $data | ForEach-Object Name))"
    $r = Start-Launcher $at @(); Check ($r.Code -eq 0 -and -not $r.Calls.Count -and $r.Text -match '(?m)^progress 1 Already built') "a second time there is nothing to do: $($r.Text)"
    New-Text (Join-Path $at "port-version.txt") "Release v1`r`nsomebody/port 2`r`n"
    $r = Start-Launcher $at @(); Check ($r.Code -eq 0 -and $r.Steps -eq "inputs engine module" -and $r.Built) "an update builds again, from the copy that is kept: $($r.Steps) $($r.Text)"
    New-Text (Join-Path $at "port-version.txt") "Release v2`r`nsomebody/port 3`r`n"; New-Text (Join-Path $at "titles\BCUS98119.hooks.txt") "changed"; New-Text (Join-Path $at "work\stop.txt") "spu"
    $r = Start-Launcher $at @(); Check ($r.Code -eq 79 -and -not $r.Built -and $r.Forward -and $r.Text.Trim() -match 'made up[^\n]*$') "a build that stops: $($r.Code) $($r.Text)"
    [IO.File]::Delete((Join-Path $at "engine\CMakeLists.txt")); $r = Start-Launcher $at @(); Check ($r.Code -eq 70 -and -not $r.Calls.Count) "a part of the port is gone: $($r.Code) $($r.Text)"
    $at = New-Port (Join-Path $tmp "l\port2")
    $r = Start-Launcher $at @(); Check ($r.Code -eq 71 -and $r.Text -match '(?m)^wrong-input game No game was chosen') "no game: $($r.Code) $($r.Text)"
    $r = Start-Launcher $at @("--game=$(New-Folder (Join-Path $tmp 'l\empty'))"); Check ($r.Code -eq 71 -and $r.Text -match '(?m)^wrong-input game There is no game in') "a folder without one: $($r.Code) $($r.Text)"
    New-Copy (Join-Path $tmp "l\eu\PS3_GAME") -Program "MADE-UP-UNKNOWN"
    $r = Start-Launcher $at @("--game=$(Join-Path $tmp 'l\eu')"); Check ($r.Code -eq 72 -and $r.Text -match '(?m)^wrong-input game .*BCES00220') "an edition that does not work yet: $($r.Code) $($r.Text)"
    New-StoreCopy (Join-Path $tmp "l\NPUA80480"); $r = Start-Launcher $at @("--game=$(Join-Path $tmp 'l\NPUA80480')"); Check ($r.Code -eq 84 -and $r.Text -match "(?m)^wrong-input disckey .*$content\.rap") "a copy from the store without its license: $($r.Code) $($r.Text)"
    $iso = Join-Path $tmp "l\image.iso"; $key = Join-Path $tmp "l\some.key"; New-Text $key "78"; Invoke-Tool $Python @("-I", $madeUp, "iso", $g, $iso, "--key", "77")
    $r = Start-Launcher $at @("--game=$iso"); Check ($r.Code -eq 84 -and $r.Text -match '(?m)^wrong-input disckey ') "an encrypted image without its key: $($r.Code) $($r.Text)"
    $r = Start-Launcher $at @("--game=$iso", "--disc-key=$key"); Check ($r.Code -eq 84 -and $r.Text -match '(?m)^wrong-input disckey .*not the one of this disc') "with a wrong key: $($r.Code) $($r.Text)"
    New-Text $key "77"; $r = Start-Launcher $at @("--game=$iso", "--disc-key=$key"); Check ($r.Code -eq 0 -and $r.Built) "with the right one: $($r.Code) $($r.Text)"
    $at = New-Port (Join-Path $tmp "l\port3"); [IO.Directory]::Delete((Join-Path $at "Sony files"), $true)
    $r = Start-Launcher $at @("--game=$g"); Check ($r.Code -eq 74 -and $r.Text -notmatch 'CategoryInfo|line:\d') "the system software cannot be had: $($r.Code) $($r.Text)"

    }
    if ($Part -in 0, 7) {
    # 7. the other copies: discs of other regions, and from the PlayStation Store
    function Test-Built([string]$What, $R, [string]$Port, [string]$Id, [string]$From) {
        $t = if ([IO.File]::Exists((Join-Path $Port "work\edition\copy.json"))) { Get-Title $Port }
        Check ($R.Code -eq 0 -and $R.Steps -eq $all -and -not @($R.Calls | Where-Object { $_ -match 'rebuild\.py' -and $_ -notmatch '--title-file \S.*work\\edition\\title\.json --only' }).Count) "${What}: $($R.Steps) $($R.Calls -join "`n") $($R.Text)"
        Check ($t.title_id -eq $Id -and $t.saves.prefix -eq "${Id}_INFAMOUS_" -and -not (Test-Archives (Join-Path $Port "game\disc\PS3_GAME") $t) -and (Get-FileSha (Join-Path $Port "eboot\EBOOT.elf")) -eq $t.eboot_elf_sha256) "${What}: what the start needs to know of it"
        $names = { param($d) @(Get-Files $d "" "" | Where-Object { $_ } | ForEach-Object { "$($_.Name) $(Get-FileSha $_.File.FullName)" } | Sort-Object) -join "`n" }
        Check ((& $names (Join-Path $Port "game\disc\PS3_GAME")) -eq (& $names $From)) "${What}: its files"
    }
    $eu = Join-Path $tmp "c\$odd\eu"; New-Copy (Join-Path $eu "PS3_GAME"); $at = New-Port (Join-Path $tmp "c\$odd\port")
    Test-Built "a European disc" (Start-Setup $at @("-Game", $eu)) $at "BCES00220" (Join-Path $eu "PS3_GAME")
    $r = Start-Setup $at @(); Check ($r.Code -eq 0 -and $r.Steps -eq "inputs engine module") "a second start only looks for changes: $($r.Steps) $($r.Text)"
    $us = New-Game (Join-Path $tmp "c\us"); $r = Start-Setup $at @("-Game", $us)
    Check ($r.Code -eq 1 -and $r.Text -match 'holds another copy of the game \(BCES00220\)' -and [IO.File]::Exists((Join-Path $at "game\disc\PS3_GAME\PARAM.SFO"))) "another copy does not take its place: $($r.Text)"
    [IO.Directory]::Delete((Join-Path $at "game\disc"), $true); $r = Start-Setup $at @("-Game", $us)
    Check ($r.Code -eq 0 -and $r.Steps -eq $all -and $r.Calls[-1] -match '--title BCUS98119 ' -and -not [IO.Directory]::GetFiles((Join-Path $at "work\edition"), "*.json").Count) "the American disc afterwards is built as ever: $($r.Calls -join "`n") $($r.Text)"
    $iso = Join-Path $tmp "c\eu.iso"; Invoke-Tool $Python @("-I", $madeUp, "iso", $eu, $iso); $at = New-Port (Join-Path $tmp "c\port2")
    Test-Built "its image" (Start-Setup $at @("-Game", $iso)) $at "BCES00220" (Join-Path $eu "PS3_GAME")
    $at = New-Port (Join-Path $tmp "c\port3"); $r = Start-Setup $at @("-Game", $eu, "-LinkGame")
    Check ($r.Code -eq 0 -and (Test-Junction (Join-Path $at "game\disc")) -and (Get-Title $at).title_id -eq "BCES00220") "a link to it: $($r.Text)"
    Remove-Junction (Join-Path $at "game\disc")

    $store = Join-Path $tmp "c\hdd\$odd\NPUA80480"; New-StoreCopy $store; $rap = Join-Path $tmp "c\lic\my.rap"; New-License $rap
    $at = New-Port (Join-Path $tmp "c\port4"); Test-Built "a copy from the store" (Start-Setup $at @("-Game", $store, "-DiscKey", $rap)) $at "NPUA80480" $store
    [IO.File]::Delete($rap); $r = Start-Setup $at @(); Check ($r.Code -eq 0 -and $r.Steps -eq "inputs engine module") "its license is not needed again: $($r.Steps) $($r.Text)"
    $pkg = Join-Path $tmp "c\pkg\a game.pkg"; New-License (Join-Path $tmp "c\pkg\$content.rap"); Invoke-Tool $Python @("-I", $madeUp, "pkg", $store, $pkg, $content)
    $at = New-Port (Join-Path $tmp "c\port5"); Test-Built "its package, the license beside it" (Start-Setup $at @("-Game", $pkg)) $at "NPUA80480" $store
    $rp = New-Rpcs3 (Join-Path $tmp "c\rpcs3"); $in = Join-Path $rp "dev_hdd0\game\NPUA80480"; New-StoreCopy $in; New-License (Join-Path $rp "dev_hdd0\home\00000001\exdata\$content.rap")
    $at = New-Port (Join-Path $tmp "c\port6"); $r = Start-Setup $at @("-Rpcs3", $rp, "-Answer", "yes"); Test-Built "the one in an RPCS3" $r $at "NPUA80480" $in
    Check ($r.Text -match 'RPCS3 has the game: inFAMOUS, US PlayStation Store copy') "it is named: $($r.Text)"

    }
    if ($Part -in 0, 6) {
    # 6. the parts alone
    # an update that was cut off: the version before it comes back first, whatever is in this folder's other scripts now
    $at = New-Port (Join-Path $tmp "u\$odd\port"); $back = Join-Path $at "work\update\before"; $lib = [IO.File]::ReadAllText((Join-Path $at "tools\setup_lib.ps1")); $g = New-Game (Join-Path $tmp "u\$odd\game")
    foreach ($case in @(0, 0), @(69, 0), @(1, 79), @("throw 'made up'", 79)) {
        New-Text (Join-Path $back "going.txt") "x"
        New-Text (Join-Path $back "update_port.ps1") ("param([string]`$Root, [switch]`$Undo)`r`nif (-not `$Undo) { exit 5 }`r`nWrite-Host `"put back`"`r`n" + $(if ($case[0] -is [string]) { $case[0] } else {
            "if ($($case[0]) -eq 0) { [IO.File]::Delete(`"`$Root\work\update\before\going.txt`"); [IO.File]::WriteAllText(`"`$Root\tools\setup_lib.ps1`", [IO.File]::ReadAllText(`"`$Root\lib.txt`"), (New-Object Text.UTF8Encoding `$true)) }`r`nexit $($case[0])" }))
        New-Text (Join-Path $at "lib.txt") $lib
        if ($case[0] -eq 0) { New-Text (Join-Path $at "tools\setup_lib.ps1") "throw 'half a file'" }
        $r = Start-Setup $at @("-Game", $g, "-CheckOnly")
        Check ($r.Code -eq $case[1] -and $r.Text -match '(?m)^put back' -and ($r.Text -match 'could not be put back') -eq ($case[1] -eq 79) -and ($r.Text -match 'Everything is there') -eq ($case[1] -eq 0)) "an update that was cut off, $($case[0]): $($r.Code) $($r.Text)"
    }
    $r = Start-Launcher $at @("--game=$g"); Check ($r.Code -eq 79 -and $r.Text -match '(?m)^progress \S+ Stopped: An update was cut off') "the same for the launcher: $($r.Code) $($r.Text)"
    New-Text (Join-Path $tmp "t\tools-cache\python\.ready") "x"; $was = $env:PORT_PYTHON; $env:PORT_PYTHON = ""
    Check (-not (Get-PortPython (Join-Path $tmp "t"))) "a Python that was taken away does not count"
    New-Text (Join-Path $tmp "t\tools-cache\python\python.exe") "x"; Check ([bool](Get-PortPython (Join-Path $tmp "t"))) "one that is there does"
    New-Text (Join-Path $tmp "t\ready\python\python.exe") "x"; Check ((Get-PortPython (Join-Path $tmp "t")) -like "*\ready\python\python.exe") "the one of the download goes first"
    $env:PORT_PYTHON = $was
    # what v0.1.0 downloaded to compile an engine
    $o = Join-Path $tmp "old"
    foreach ($f in "tools-cache\llvm\.ready", "tools-cache\llvm\bin\x.exe", "tools-cache\msvc\.ready", "tools-cache\mine\x", "tools-cache\cmake\x", "tools-cache\ps3tool.py", "deps\glslang-src\x", "deps\Vulkan-Headers\x", "work\port\build\build.ninja", "work\port\build\InfamousRecomp.exe") { New-Text (Join-Path $o $f) "x" }
    New-Text (Join-Path $o "config.local.json") '{"llvm": "D:/llvm"}'; [void](Remove-OldTools $o); Check ([IO.File]::Exists((Join-Path $o "tools-cache\llvm\bin\x.exe"))) "somebody who has set tools of their own keeps all"
    New-Text (Join-Path $o "config.local.json") '{"rpcs3": "D:/rpcs3"}'; [void](Remove-OldTools $o)
    Check ((@(Get-ChildItem -LiteralPath $o -Recurse -File | ForEach-Object { $_.FullName.Substring($o.Length + 1) } | Sort-Object) -join " ") -eq "config.local.json tools-cache\cmake\x tools-cache\mine\x tools-cache\ps3tool.py work\port\build\InfamousRecomp.exe") "the old build tools go, and nothing else: $(@(Get-ChildItem -LiteralPath $o -Recurse -File | ForEach-Object Name))"
    New-Text (Join-Path $tmp "t\new") "new"; New-Text (Join-Path $tmp "t\old") "old"; [IO.File]::SetAttributes((Join-Path $tmp "t\old"), "ReadOnly")
    $held = [IO.File]::Open((Join-Path $tmp "t\new"), "Open", "Read", "Read")
    $ps = [PowerShell]::Create(); [void]$ps.AddScript({ param($h) Start-Sleep -Milliseconds 1200; $h.Close() }).AddArgument($held); $go = $ps.BeginInvoke()
    Move-Over (Join-Path $tmp "t\new") (Join-Path $tmp "t\old"); [void]$ps.EndInvoke($go)
    Check ([IO.File]::ReadAllText((Join-Path $tmp "t\old")) -eq "new") "a file that a virus scanner holds for a moment is waited for"
    Check ((Test-Throws { Invoke-Tool (Join-Path $tmp "nothing.exe") @() }) -match 'Windows does not start') "a program that Windows does not start"
    Check ((ConvertTo-Argument 'a b\') -eq '"a b\\"' -and (ConvertTo-Argument 'x"y') -eq '"x\"y"' -and (ConvertTo-Argument "") -eq '""' -and (ConvertTo-Argument 'a&b') -eq 'a&b') "arguments are quoted"
    foreach ($s in 'a b\', '100% & "q" ^', "$odd\", '$(calc)', "it's; x") { $script:got = ""; Invoke-Tool $Python @("-c", "import sys; print(sys.argv[1])", $s) "" { param($l) $script:got = $l }; Check ($script:got -ceq $s) "a program gets '$s' as it is: '$($script:got)'" }
    Check ((Get-BuildJobs 16 64) -eq 15 -and (Get-BuildJobs 16 8) -eq 5 -and (Get-BuildJobs 1 2) -eq 1) "how many compile at once"
    $n = Get-SpaceNeeded (New-Folder (Join-Path $tmp "e")) "BCUS98119" 6GB; $m = Get-SpaceNeeded (Join-Path $tmp "e") "BCUS98119" 6GB $true
    Check (($n.Values | Measure-Object -Sum).Sum -gt 8GB -and ($m.Values | Measure-Object -Sum).Sum -gt 9GB) "the space that is needed, without and with the copy the game makes from another drive"
    Check ((Test-Throws { Save-File "https://127.0.0.1/x" (Join-Path $tmp "x") "x" "" }) -match 'no hash is known') "a download without a known hash is refused"
    # a server on this PC with made-up files
    New-Text (Join-Path $tmp "www\f.bin") "right"; $sha = Get-FileSha (Join-Path $tmp "www\f.bin")
    $psi = New-Object Diagnostics.ProcessStartInfo $Python; $psi.Arguments = "-u -m http.server 0 --bind 127.0.0.1 --directory " + (ConvertTo-Argument (Join-Path $tmp "www"))
    $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true; $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    $srv = [Diagnostics.Process]::Start($psi)
    try {
        $port = [regex]::Match($srv.StandardOutput.ReadLine(), 'port (\d+)').Groups[1].Value
        $f = Join-Path $tmp "got.bin"
        Save-File "http://127.0.0.1:$port/f.bin" $f "a file" $sha 0; Check ([IO.File]::Exists($f)) "a download with the right hash"
        [IO.File]::Delete($f)
        $why = Test-Throws { Save-File "http://127.0.0.1:$port/f.bin" $f "a file" ("0" * 64) 0 }
        Check ($why -match 'not used' -and -not [IO.File]::Exists($f) -and -not [IO.File]::Exists("$f.part")) "one with another hash is thrown away: $why"
    } finally { $srv.Kill() }
    }
} finally {
    Remove-LinksInto $tmp $links
    Get-ChildItem -LiteralPath $tmp -Recurse -Directory -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue | ForEach-Object { [IO.Directory]::Delete($_.FullName, $false) }
    try { [IO.Directory]::Delete($tmp, $true) } catch { Write-Host "left behind: $tmp ($($_.Exception.Message))" }
}
Write-Host ""
"$($script:done - $script:bad) of $($script:done) checks passed"
exit [int]($script:bad -gt 0)
