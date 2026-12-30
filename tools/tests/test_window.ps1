# The window "inFAMOUS.exe" (tools\installer) and what it asks: tools\check_game.ps1 with made-up copies, tools\recomplauncher.ps1's word
# --own-folders, and the window itself with scripts that stand in for the real ones. No game, no download, no Setup; it opens no page.
#   python -I tools\installer\build.py --test
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\tests\test_window.ps1 [-Exe <the test build>] [-Keep]
# Without the test build the window's part is left out, and it says so. -Keep: the folder with all of it stays.
param([string]$Exe = "", [switch]$Keep)
$ErrorActionPreference = "Stop"
$tools = Split-Path -Parent $PSScriptRoot; $repo = Split-Path -Parent $tools
if (-not $Exe) { $Exe = Join-Path $repo "work\installer-test\inFAMOUS.exe" }
$arabic = -join ([char[]](0x0639, 0x0644, 0x064A)); $umlauts = -join ([char[]](0xC4, 0x20, 0xF6, 0xDF))
$tmp = Join-Path ([IO.Path]::GetTempPath()) "i1w$PID"
$utf8 = New-Object Text.UTF8Encoding $false
$script:bad = 0; $script:done = 0
function Check([bool]$Ok, [string]$What) { $script:done++; if (-not $Ok) { $script:bad++; Write-Host "WRONG: $What" -ForegroundColor Red } }
function New-File([string]$P, [byte[]]$Bytes) { [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($P)); [IO.File]::WriteAllBytes($P, $Bytes) }
function New-Text([string]$P, [string]$Text) { New-File $P $utf8.GetBytes($Text) }
function Get-Bytes([string]$Text) { , [Text.Encoding]::ASCII.GetBytes($Text) }
function Get-BigBytes([long]$V, [int]$N) { $b = [BitConverter]::GetBytes($V); [Array]::Reverse($b); , [byte[]]$b[(8 - $N)..7] }

# a program with its output, for a player whose folders are in $tmp\user
function Invoke-It([string]$File, [string[]]$Words, [hashtable]$Set = @{}) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo $File
    $psi.Arguments = ($Words | ForEach-Object { '"' + ($_ -replace '(\\+)$', '$1$1') + '"' }) -join " "
    $psi.EnvironmentVariables["APPDATA"] = "$tmp\user\Roaming"; $psi.EnvironmentVariables["LOCALAPPDATA"] = "$tmp\user\Local"
    foreach ($k in "RECOMPLAUNCHER", "RECOMPLAUNCHER_DATA") { $psi.EnvironmentVariables.Remove($k) }
    foreach ($k in $Set.Keys) { $psi.EnvironmentVariables[$k] = $Set[$k] }
    $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true; $psi.StandardOutputEncoding = $utf8
    $p = [Diagnostics.Process]::Start($psi); $e = $p.StandardError.ReadToEndAsync(); $o = $p.StandardOutput.ReadToEnd()
    if (-not $p.WaitForExit(60000)) { $p.Kill(); $o += "TOO LONG" }
    [pscustomobject]@{ Code = $p.ExitCode; Text = $o; Error = $e.Result }
}
$ps = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
function Invoke-Script([string]$File, [string[]]$Words, [hashtable]$Set = @{}) { Invoke-It $ps (@("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $File) + $Words) $Set }

# ---------------------------------------------------------------- made-up copies of the game

function New-Sfo([string]$Title, [string]$Id, [string]$Category) {
    $keys = New-Object IO.MemoryStream; $data = New-Object IO.MemoryStream; $list = @()
    foreach ($e in @("CATEGORY", $Category), @("TITLE", $Title), @("TITLE_ID", $Id)) {
        $v = $utf8.GetBytes($e[1] + "`0"); $k = $utf8.GetBytes($e[0] + "`0")
        $list += , @($keys.Length, $v.Length, $data.Length)
        $keys.Write($k, 0, $k.Length); $data.Write($v, 0, $v.Length)
    }
    $b = New-Object IO.MemoryStream; $w = New-Object IO.BinaryWriter $b
    $w.Write([byte[]](0, 0x50, 0x53, 0x46)); $w.Write([int]0x101); $w.Write([int](20 + 16 * $list.Count)); $w.Write([int](20 + 16 * $list.Count + $keys.Length)); $w.Write([int]$list.Count)
    foreach ($l in $list) { $w.Write([uint16]$l[0]); $w.Write([uint16]0x0204); $w.Write([int]$l[1]); $w.Write([int]$l[1]); $w.Write([int]$l[2]) }
    $w.Write($keys.ToArray()); $w.Write($data.ToArray())
    , $b.ToArray()
}
# the program: with a content ID it needs that license
function New-Program([string]$Content = "") {
    $b = New-Object byte[] 0x400
    [Array]::Copy([byte[]](0x53, 0x43, 0x45, 0), $b, 4)
    if ($Content) {
        [Array]::Copy((Get-BigBytes 0x100 8), 0, $b, 0x58, 8); [Array]::Copy((Get-BigBytes 0x100 8), 0, $b, 0x60, 8)
        [Array]::Copy((Get-Bytes "NPD"), 0, $b, 0x120, 3); $b[0x12B] = 2
        [Array]::Copy((Get-Bytes $Content), 0, $b, 0x130, $Content.Length)
    }
    , $b
}
function New-Game([string]$At, [string]$Title, [string]$Id, [string]$Category = "DG", [string]$Archive = "PSAR....", [string]$Content = "") {
    New-File "$At\PARAM.SFO" (New-Sfo $Title $Id $Category)
    New-File "$At\USRDIR\EBOOT.BIN" (New-Program $Content)
    New-File "$At\USRDIR\cache\psarc\install1\one.psarc_s" (Get-Bytes $Archive)
}
# an archive with two files of one and a half blocks, as the game's are: it says itself how long it has to be. The file that begins last stands first
function New-Archive([int]$Behind = 0) {
    $m = New-Object IO.MemoryStream; $table = 32 + 2 * 30 + 4 * 2; $put = { param([byte[]]$b) $m.Write($b, 0, $b.Length) }
    & $put (Get-Bytes "PSAR"); & $put ([byte[]](0, 1, 0, 4)); & $put (Get-Bytes "zlib"); foreach ($v in $table, 30, 2, 65536, 0) { & $put (Get-BigBytes $v 4) }
    foreach ($e in @(0, ($table + 66036)), @(2, $table)) { & $put (New-Object byte[] 16); & $put (Get-BigBytes $e[0] 4); & $put (Get-BigBytes 98304 5); & $put (Get-BigBytes $e[1] 5) }
    foreach ($v in 0, 700, 0, 500) { & $put (Get-BigBytes $v 2) }           # (0: a whole block)
    & $put (New-Object byte[] (66036 + 66236 + $Behind)); , $m.ToArray()
}
# a disc image out of (path, bytes) pairs: ISO 9660, every folder in one sector
function New-Iso([string]$At, $Files, [string]$DiscId) {
    $dirs = [ordered]@{ "" = @{} }; $next = 20
    foreach ($f in $Files) {
        $parts = $f[0].Split("/"); $p = ""
        for ($i = 0; $i -lt $parts.Count - 1; $i++) { $q = ($p + "/" + $parts[$i]).Trim("/"); if (-not $dirs.Contains($q)) { $dirs[$q] = @{}; $dirs[$p][$parts[$i]] = $q }; $p = $q }
        $dirs[$p][$parts[-1]] = , $f[1]
    }
    $where = @{}; foreach ($d in $dirs.Keys) { $where[$d] = $next++ }
    $disk = @{}
    foreach ($d in @($dirs.Keys)) {
        $m = New-Object IO.MemoryStream
        $add = { param($Name, $Sector, $Size, $Dir)
            [byte[]]$n = if ($Name -is [byte]) { [byte[]]@($Name) } else { Get-Bytes $(if ($Dir) { $Name } else { "$Name;1" }) }
            $r = New-Object byte[] ((33 + $n.Length + 1) -band -2)
            $r[0] = $r.Length; [BitConverter]::GetBytes([int]$Sector).CopyTo($r, 2); [BitConverter]::GetBytes([int]$Size).CopyTo($r, 10); $r[25] = if ($Dir) { 2 } else { 0 }; $r[32] = $n.Length; $n.CopyTo($r, 33)
            $m.Write($r, 0, $r.Length) }
        & $add ([byte]0) $where[$d] 2048 $true; & $add ([byte]1) $where[$d] 2048 $true
        foreach ($n in $dirs[$d].Keys) {
            $v = $dirs[$d][$n]
            if ($v -is [string]) { & $add $n $where[$v] 2048 $true } else { $b = [byte[]]$v[0]; & $add $n $next $b.Length $false; $disk[$next] = $b; $next += [Math]::Max(1, [Math]::Ceiling($b.Length / 2048)) }
        }
        $disk[$where[$d]] = $m.ToArray()
    }
    $img = New-Object byte[] ($next * 2048)
    (Get-Bytes "PlayStation3").CopyTo($img, 2048); (Get-Bytes ($DiscId.Insert(4, "-").PadRight(16))).CopyTo($img, 2064)
    $img[32768] = 1; (Get-Bytes "CD001").CopyTo($img, 32769); [BitConverter]::GetBytes([int]$where[""]).CopyTo($img, 32768 + 158); [BitConverter]::GetBytes(2048).CopyTo($img, 32768 + 166)
    $img[34816] = 255; (Get-Bytes "CD001").CopyTo($img, 34817)
    foreach ($s in $disk.Keys) { $disk[$s].CopyTo($img, $s * 2048) }
    New-File $At $img
}
function New-Package([string]$At, [string]$Content, [int]$Drm, [int]$Type, [int]$Short = 0) {
    $b = New-Object byte[] 0x200
    foreach ($x in @(0, [byte[]](0x7F, 0x50, 0x4B, 0x47)), @(8, (Get-BigBytes 0xC0 4)), @(12, (Get-BigBytes 2 4)), @(0x20, (Get-BigBytes 0x100 8)), @(0x28, (Get-BigBytes (0x100 + $Short) 8)), @(0x30, (Get-Bytes $Content)),
                   @(0xC0, (Get-BigBytes 1 4)), @(0xC4, (Get-BigBytes 4 4)), @(0xC8, (Get-BigBytes $Drm 4)), @(0xCC, (Get-BigBytes 2 4)), @(0xD0, (Get-BigBytes 4 4)), @(0xD4, (Get-BigBytes $Type 4))) { ([byte[]]$x[1]).CopyTo($b, $x[0]) }
    New-File $At $b
}

# the look at $Copy: its lines as a table, checked against $Want (a pattern for each name; "" = not there)
function Look([string]$Copy, [hashtable]$Want, [string]$KeyFile = "") {
    $r = Invoke-Script "$port\tools\check_game.ps1" (@("-Game", $Copy) + @(if ($KeyFile) { "-Key"; $KeyFile }))
    $t = @{}; foreach ($l in $r.Text -split '\r?\n') { if ($l -match '^(\w+): (.*)$') { $t[$Matches[1]] = $Matches[2] } }
    foreach ($k in $Want.Keys) { Check $(if ($Want[$k]) { $t[$k] -match $Want[$k] } else { -not $t.ContainsKey($k) }) "$Copy`: $k should be '$($Want[$k])': $($r.Text) $($r.Error)" }
    Check ($r.Code -eq 0) "$Copy`: ends with $($r.Code)"
}

try {
    # a port folder with a difficult name, and in it: the real check, the real recomplauncher.json, and stand-ins for the scripts that work
    $port = "$tmp\my port [1] $umlauts $arabic"; $c = "$tmp\copies $umlauts $arabic"
    foreach ($f in "tools\check_game.ps1", "tools\recomplauncher.ps1", "recomplauncher.json") { New-File "$port\$f" ([IO.File]::ReadAllBytes("$repo\$f")) }
    New-Text "$port\titles\BCUS98119.json" '{"title_id": "BCUS98119", "archives": [{"path": "cache/psarc/install1/one.psarc_s", "bytes": 8}]}'

    # ---------------------------------------------------------------- which copy it is
    New-Game "$c\us\PS3_GAME" "inFAMOUS$([char]0x2122)" "BCUS98119"
    Look "$c\us" @{ kind = "^disc$"; title = "^BCUS98119$"; region = "^US$"; name = "^inFAMOUS$"; result = "^ok$"; note = "" }
    foreach ($p in "$c\us\PS3_GAME", "$c\us\PS3_GAME\USRDIR") { Look $p @{ result = "^ok$"; title = "^BCUS98119$" } }
    New-Game "$c\more\one [EU]\PS3_GAME" "inFAMOUS" "BCES00220"; New-Game "$c\more\another\PS3_GAME" "Some Game" "BCES00001"
    Look "$c\more" @{ title = "^BCES00220$"; region = "^Europe$"; result = "^ok$"; note = "hardly been tried" }
    Look "$c\more\another" @{ result = "^no$"; problem = "This is Some Game \(BCES00001\)" }
    New-Game "$c\two\PS3_GAME" "inFAMOUS 2" "BCES01143"; Look "$c\two" @{ result = "^no$"; problem = "inFAMOUS 2 \(BCES01143\)" }
    New-Game "$c\locked\PS3_GAME" "inFAMOUS" "BCES00220" "DG" "xxxxxxxx"; Look "$c\locked" @{ result = "^no$"; encrypted = "yes"; problem = "still encrypted" }
    New-Game "$c\short\PS3_GAME" "inFAMOUS" "BCUS98119" "DG" "PSAR"; Look "$c\short" @{ result = "^no$"; problem = "right size" }
    foreach ($x in @("whole", 0, "^ok$"), @("longer", 2048, "^ok$"), @("cut", -1, "^no$"), @("table", -132200, "^no$")) {       # another pressing of the American disc
        $at = "$c\pressing $($x[0])"; New-Game "$at\PS3_GAME" "inFAMOUS" "BCUS98119"; $b = New-Archive ([Math]::Max(0, $x[1])); if ($x[1] -lt 0) { [Array]::Resize([ref]$b, $b.Length + $x[1]) }
        New-File "$at\PS3_GAME\USRDIR\cache\psarc\install1\one.psarc_s" $b; Look $at @{ result = $x[2]; problem = $(if ($x[2] -eq "^no$") { "right size" } else { "" }) }
    }
    New-Game "$c\part\PS3_GAME" "inFAMOUS" "BCUS98119"; [IO.File]::Delete("$c\part\PS3_GAME\USRDIR\EBOOT.BIN"); Look "$c\part" @{ result = "^no$"; problem = "EBOOT\.BIN is missing" }
    New-File "$c\save\PARAM.SFO" (New-Sfo "inFAMOUS" "BCUS98119" "SD"); Look "$c\save" @{ result = "^no$"; problem = "a save" }
    New-File "$c\update\PARAM.SFO" (New-Sfo "inFAMOUS" "BCUS98119" "GD"); Look "$c\update" @{ result = "^no$"; problem = "only an update" }
    [void][IO.Directory]::CreateDirectory("$c\nothing"); Look "$c\nothing" @{ result = "^no$"; problem = "no game here" }
    Look "$c\gone" @{ result = "^no$"; problem = "not there" }

    # from the store: the license beside it, chosen, wrong, not there
    $id = "UP9000-NPUA80480_00-INFAMOUS00000001"
    New-Game "$c\store\NPUA80480" "inFAMOUS" "NPUA80480" "HG" "PSAR...." $id
    Look "$c\store\NPUA80480" @{ kind = "^store$"; region = "^US$"; result = "^needs$"; needs = "^rap $id$"; problem = "$id\.rap" }
    New-File "$c\my.rap" (New-Object byte[] 16); New-File "$c\bad.rap" (New-Object byte[] 5)
    Look "$c\store\NPUA80480" @{ result = "^ok$"; needs = "" } "$c\my.rap"
    Look "$c\store\NPUA80480" @{ result = "^needs$"; problem = "no license" } "$c\bad.rap"
    New-File "$c\store\$id.rap" (New-Object byte[] 16); Look "$c\store\NPUA80480" @{ result = "^ok$" }
    New-Package "$c\pkg\game.pkg" $id 2 5; Look "$c\pkg\game.pkg" @{ kind = "^package$"; title = "^NPUA80480$"; result = "^needs$"; needs = "^rap " }
    Look "$c\pkg" @{ result = "^no$"; use = "game\.pkg$" }
    New-Package "$c\pkg2\dlc.pkg" $id 2 4; Look "$c\pkg2\dlc.pkg" @{ result = "^no$"; problem = "update or an add-on" }
    New-Package "$c\pkg3\cut.pkg" $id 3 5 5000000; Look "$c\pkg3\cut.pkg" @{ result = "^no$"; problem = "5 MB of it are missing" }

    # disc images
    $sfo = New-Sfo "inFAMOUS" "BCES00220" "DG"; $big = [byte[]]((Get-Bytes "PSAR") + (New-Object byte[] 5000))
    New-Iso "$c\img\open.iso" @(@("PS3_GAME/PARAM.SFO", $sfo), @("PS3_GAME/USRDIR/cache/psarc/install1/one.psarc_s", $big)) "BCES00220"
    Look "$c\img\open.iso" @{ kind = "^image$"; title = "^BCES00220$"; encrypted = "^no$"; result = "^ok$" }
    $raw = [byte[]](1..200); New-Iso "$c\img\raw.iso" @(@("PS3_GAME/PARAM.SFO", $raw), @("PS3_GAME/USRDIR/cache/psarc/install1/one.psarc_s", $raw)) "BCES00220"
    Look "$c\img\raw.iso" @{ title = "^BCES00220$"; encrypted = "^yes$"; result = "^needs$"; needs = "^disc-key$" }
    New-File "$c\some.dkey" (Get-Bytes ("0" * 32)); Look "$c\img\raw.iso" @{ result = "^ok$" } "$c\some.dkey"
    [IO.File]::Copy("$c\some.dkey", "$c\img\raw.dkey"); Look "$c\img\raw.iso" @{ result = "^ok$"; note = "." }
    $cut = [IO.File]::ReadAllBytes("$c\img\open.iso"); New-File "$c\img\cut.iso" ([byte[]]$cut[0..($cut.Length - 4097)]); Look "$c\img\cut.iso" @{ result = "^no$"; problem = "not whole" }
    New-File "$c\img\junk.iso" (Get-Bytes "this is no disc"); Look "$c\img\junk.iso" @{ result = "^no$"; problem = "cannot be read as a disc image" }
    New-File "$c\img\game.zip" (Get-Bytes "PK.."); Look "$c\img\game.zip" @{ result = "^no$"; problem = "Unpack it" }
    Look "$c\us\PS3_GAME\USRDIR\EBOOT.BIN" @{ result = "^no$"; use = "\\us$" }

    # ---------------------------------------------------------------- --own-folders
    foreach ($f in "tools\start_game.ps1", "engine\CMakeLists.txt") { New-Text "$port\$f" "" }
    New-Text "$port\tools\setup.ps1" 'param($Answer, [switch]$AcceptMsvcLicense, $Upscalers, $Game, $DiscKey); [IO.File]::WriteAllText("$PSScriptRoot\..\setup.txt", "$Game|$DiscKey|$AcceptMsvcLicense|$Upscalers|$env:RECOMPLAUNCHER_DATA|"); [void][IO.Directory]::CreateDirectory("$PSScriptRoot\..\work"); exit 0'
    New-Text "$port\port-version.txt" "Release v0.1.0 (x.zip)`r`nsomebody/port abc`r`n"
    $r = Invoke-Script "$port\tools\recomplauncher.ps1" "--prepare", "--own-folders", "--game=$c\us", "--accept-msvc-license", "--dlss" @{ RECOMPLAUNCHER_DATA = "$tmp\other" }
    Check ($r.Code -eq 0 -and [IO.File]::ReadAllText("$port\setup.txt") -eq "$c\us||False|||") "--own-folders: Setup gets the game and no folder, and v0.1.0's options do no harm: $($r.Text) $([IO.File]::ReadAllText("$port\setup.txt"))"
    Check (-not [IO.Directory]::Exists("$port\recompdata") -and -not [IO.Directory]::Exists("$tmp\other")) "--own-folders: no recompdata"
    [IO.File]::Delete("$port\setup.txt")
    foreach ($f in "work\port\build\InfamousRecomp.exe", "work\port\build\SDL3.dll", "work\port\build\InfamousGame.dll", "eboot\EBOOT.elf", "game\disc\PS3_GAME\PARAM.SFO") { New-File "$port\$f" ([byte[]](1, 2)) }
    $r = Invoke-Script "$port\tools\recomplauncher.ps1" "--prepare", "--own-folders", "--dlss"
    Check ([IO.File]::Exists("$port\setup.txt")) "--own-folders: a built game is looked through again: $($r.Text)"
    $r = Invoke-Script "$port\tools\recomplauncher.ps1" "--prepare", "--dlss"
    Check ($r.Text -match 'Already built') "without it a built game is left alone: $($r.Text)"
    foreach ($d in "work", "eboot", "game", "recompdata") { if ([IO.Directory]::Exists("$port\$d")) { [IO.Directory]::Delete("$port\$d", $true) } }

    # ---------------------------------------------------------------- what the window relies on
    $source = [IO.File]::ReadAllText("$tools\installer\main.cpp"); $all = [IO.File]::ReadAllText("$tools\setup.ps1") + [IO.File]::ReadAllText("$tools\recomplauncher.ps1")
    $table = [regex]::Match($source, '(?s)Phase Phases\[\] = \{(.*?)\};').Groups[1].Value
    $titles = @([regex]::Matches($table, '\{ "([^"]+)",') | ForEach-Object { $_.Groups[1].Value })
    Check ($titles.Count -eq 6) "the window knows six steps: $($titles.Count)"
    foreach ($t in $titles) { Check ($all.Contains("`"$t`"")) "Setup has no step '$t' any more (main.cpp, Phases)" }
    $json = [IO.File]::ReadAllText("$repo\recomplauncher.json") | ConvertFrom-Json
    foreach ($m in [regex]::Matches([regex]::Match($source, '(?s)Advice\[\] = \{(.*?)\};').Groups[1].Value, '\{ (\d+),')) { Check ([bool]$json.exit_codes.($m.Groups[1].Value)) "exit code $($m.Groups[1].Value) is not in recomplauncher.json" }

    # ---------------------------------------------------------------- the window
    if (-not [IO.File]::Exists($Exe)) { Write-Host "LEFT OUT: the window itself, there is no test build in $Exe" }
    else {
        $data = "$tmp\user\Roaming\inFAMOUS-port"
        # what the window knows at its end, as a table; $Do: main.cpp, "for tests"
        function Window([string]$Do = "", [string[]]$More = @()) {
            $r = Invoke-It $Exe (@("--folder", $port, "--say", "$tmp\said.txt") + @(if ($Do) { "--do"; $Do }) + $More) @{ RECOMPLAUNCHER_DATA = "$tmp\other" }
            Check ($r.Code -eq 0) "the window ends with $($r.Code) ($Do)"
            $t = @{ all = [IO.File]::ReadAllText("$tmp\said.txt") }
            foreach ($l in $t.all -split "`n") { if ($l -match '^(\w+): (.*)$' -and -not $t.ContainsKey($Matches[1])) { $t[$Matches[1]] = $Matches[2] } }
            $t
        }
        $build = { foreach ($f in "work\port\build\InfamousRecomp.exe", "work\port\build\SDL3.dll", "work\port\build\InfamousGame.dll", "eboot\EBOOT.elf") { New-File "$port\$f" ([byte[]](1, 2)) } }
        # a stand-in: writes down its words and variables, says what is in say.txt, ends with the number in ends.txt
        $stub = '$ErrorActionPreference = "Stop"; $root = Split-Path -Parent $PSScriptRoot; $me = [IO.Path]::GetFileNameWithoutExtension($PSCommandPath)
$a = [Environment]::GetCommandLineArgs(); [IO.File]::WriteAllText("$root\given-$me.txt", (($a[([Array]::IndexOf($a, "-File") + 2)..($a.Count - 1)] -join "|") + "|data=$env:RECOMPLAUNCHER_DATA|launcher=$env:RECOMPLAUNCHER|window=$env:PORT_WINDOW"))
$o = New-Object IO.StreamWriter ([Console]::OpenStandardOutput(), (New-Object Text.UTF8Encoding $false)); $o.Write([IO.File]::ReadAllText("$root\say-$me.txt")); $o.Flush()
if ([IO.File]::Exists("$root\hang.txt")) { $c = [Diagnostics.Process]::Start("$env:SystemRoot\System32\ping.exe", "-n 60 127.0.0.1"); [IO.File]::WriteAllText("$root\child.txt", $c.Id); $c.WaitForExit() }
exit [int][IO.File]::ReadAllText("$root\ends-$me.txt")'
        function Set-Stub([string]$Name, [string]$Say, [int]$Ends) {
            New-Text "$port\tools\$Name.ps1" $stub; [IO.File]::WriteAllText("$port\say-$Name.txt", $Say, $utf8); [IO.File]::WriteAllText("$port\ends-$Name.txt", "$Ends")
            [IO.File]::Delete("$port\given-$Name.txt")
        }
        function Get-Given([string]$Name) { if ([IO.File]::Exists("$port\given-$Name.txt")) { [IO.File]::ReadAllText("$port\given-$Name.txt") } else { "" } }

        $w = Window
        Check ($w.page -eq "install" -and $w.data -eq $data) "first start: $($w.all)"
        Check (-not [IO.File]::Exists("$data\settings.ini")) "nothing is written by looking"

        # choose a copy, then INSTALL: 1 = the burst
        Set-Stub "recomplauncher" "progress 0.1 The game's files: 5 MB`na line`nprogress 1 Ready to play`n" 0
        $w = Window "drop=$c\more,wait"; Check ($w.good -eq "yes" -and $w.what -match 'Ready: inFAMOUS, BCES00220 \(Europe\)') "a dropped folder: $($w.all)"
        $w = Window "drop=$c\pkg,wait"; Check ($w.pick -like "*\game.pkg" -and $w.needs -eq "rap") "the package in a dropped folder: $($w.all)"
        $w = Window "drop=$c\two,wait,press=1"; Check ($w.page -eq "install" -and $w.good -eq "no" -and $w.caption -match "can't be used" -and -not (Get-Given "recomplauncher")) "a wrong game: $($w.all)"
        $w = Window "press=1"; Check ($w.caption -match 'First choose') "INSTALL without a game: $($w.all)"
        & $build
        [IO.Directory]::Move("$port\work", "$port\work.off")                       # (built only when the script has ended)
        $w = Window "drop=$c\us,wait,press=1,wait"
        $g = Get-Given "recomplauncher"
        Check ($g -eq "--prepare|--own-folders|--game=$c\us|data=|launcher=|window=1") "what the script is given: $g"
        Check ($w.page -eq "failed" -and $w.code -eq "83") "a game that is gone after the build: $($w.all)"
        [IO.Directory]::Move("$port\work.off", "$port\work")
        $w = Window "press=1,wait" "--game", "$c\img\open.iso"
        Check ($w.page -eq "home" -and $w.caption -match '^Done!' -and $w.all -match "step: The game's files") "an install that ends well: $($w.all)"
        [IO.Directory]::Delete("$port\work", $true)

        # every way it can stop
        foreach ($x in @(72, "wrong-input game This is a made-up reason.`nprogress 0.01 Stopped: This is a made-up reason.`n", "made-up reason"), @(73, "progress 0.01 Stopped: 6 GB more.`n", "6 GB more"),
                       @(84, "wrong-input disckey No key.`nprogress 0.1 Stopped: No key.`n", "No key"), @(79, "progress 0.5 Stopped: No umlaut $umlauts is lost.`n", $umlauts), @(1, "", "did not let")) {
            Set-Stub "recomplauncher" $x[1] $x[0]
            $w = Window "drop=$c\us,wait,press=1,wait"
            Check ($w.page -eq "failed" -and $w.code -eq $(if ($x[0] -eq 1) { 83 } else { $x[0] }) -and $w.why -match $x[2]) "it stops with $($x[0]): $($w.all)"
        }
        # the key that was missing, chosen on the page that says so: it goes on with it
        Set-Stub "recomplauncher" "wrong-input disckey No key.`nprogress 0.1 Stopped: No key.`n" 84
        [void](Window "drop=$c\us,wait,press=1,wait,key=$c\some.dkey,wait")
        Check ((Get-Given "recomplauncher") -match '\|--disc-key=[^|]*some\.dkey\|') "the chosen key: $(Get-Given "recomplauncher")"
        # Stop ends the script and what it has started
        [IO.File]::WriteAllText("$port\hang.txt", "")
        $w = Window "drop=$c\us,wait,press=1,wait=4000,press=6"
        $child = [int][IO.File]::ReadAllText("$port\child.txt"); Start-Sleep -Milliseconds 300
        Check ($w.page -eq "install" -and $w.caption -match '^Stopped' -and -not (Get-Process -Id $child -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -eq "ping" })) "Stop: $($w.all)"
        [IO.File]::Delete("$port\hang.txt")
        # a Setup that was stopped: the copy from then
        New-File "$port\work\setup.json" $utf8.GetBytes((ConvertTo-Json @{ game = "$c\us"; key = "" }))
        $w = Window "wait"; Check ($w.pick -eq "$c\us" -and $w.good -eq "yes" -and $w.caption -match 'goes on') "it goes on with the copy from before: $($w.all)"
        [IO.File]::Delete("$port\work\setup.json")

        # the launcher: PLAY, settings, update, report
        & $build
        New-File "$data\settings.ini" $utf8.GetBytes("# mine`r`nMY_OWN = 5`r`n PS3_FOV = 85`r`nPS3RECOMP_FPS_CAP=30`r`n")
        $w = Window; Check ($w.page -eq "home" -and $w.all -match 'Frame rate cap = 30' -and $w.all -match 'Field of view = 85') "a built game: $($w.all)"
        $w = Window "press=200,press=204"
        $ini = [IO.File]::ReadAllText("$data\settings.ini")
        Check ($ini -eq "# mine`r`nMY_OWN = 5`r`nPS3_FOV=90`r`nPS3RECOMP_FPS_CAP=60`r`n") "the settings are saved, the other lines stay: $ini"
        Set-Stub "start_game" "Starting inFAMOUS.`n" 0
        $w = Window "press=1,wait"; Check ($w.closed -eq "yes" -and (Get-Given "start_game") -eq "-Answer|yes|data=|launcher=|window=1") "PLAY: $(Get-Given "start_game") $($w.all)"
        Set-Stub "start_game" "Starting inFAMOUS.`n`nThe game stopped with an error (0xC0000005).`nWhat it wrote is somewhere`nDetails: start.log`n" 81
        $w = Window "press=1,wait"; Check ($w.page -eq "failed" -and $w.code -eq 81 -and $w.why -match '^The game stopped with an error') "a game that stops: $($w.all)"
        Set-Stub "update_port" "progress 0.1 Downloading the new version`nprogress 1 Ready to play: v9`n" 0
        $w = Window "wait" "--update"; Check ($w.page -eq "home" -and $w.caption -match 'Up to date' -and (Get-Given "update_port") -match 'data=\|launcher=\|window=1$') "--update: $($w.all)"
        [IO.File]::Delete("$port\tools\update_port.ps1"); $w = Window "" "--update"; Check ($w.page -eq "failed" -and $w.code -eq 70) "--update without its script: $($w.all)"
        Set-Stub "report" "The report: C:\x.zip`n" 0
        $w = Window "press=9,wait,press=10"; Check ($w.report -match 'is ready' -and [IO.File]::ReadAllText("$port\opened.txt") -match 'https://github.com/madkils/inFAMOUS-1-PC-Port/issues') "a report: $($w.all)"
        # on the desktop and in Steam: only where the scripts are there. A made-up "Python" takes the place of the real one: no Steam is touched
        Check ($w.all -notmatch 'button: (16|17)') "no buttons without their scripts: $($w.all)"
        Set-Stub "shortcut" "Shortcut made: x`nShortcut made: y`n" 0
        $w = Window "press=17,wait"; Check ((Get-Given "shortcut") -like "-Desktop|-StartMenu|*" -and $w.caption -match '^Made: "inFAMOUS') "shortcuts: $(Get-Given "shortcut") $($w.all)"
        Set-Stub "shortcut" "The shortcut could not be made: no room`n" 1
        $w = Window "press=17,wait"; Check ($w.caption -match 'no room') "shortcuts that fail: $($w.all)"
        Add-Type -OutputAssembly "$tmp\python.exe" -OutputType ConsoleApplication -TypeDefinition @'
using System; using System.IO;
class Python { static int Main(string[] a) {
    if (a.Length == 1) { File.WriteAllText(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "updated.txt"), a[0]); return 0; }
    string root = Path.GetDirectoryName(Path.GetDirectoryName(a[1])), line = string.Join("|", a, 2, a.Length - 2);
    File.AppendAllText(Path.Combine(root, "given-steam.txt"), a[0] + "|" + line + "\n");
    bool runs = File.Exists(Path.Combine(root, "steam-runs.txt")), closes = line.Contains("--close-steam");
    Console.WriteLine(runs && !closes ? "Steam is running." : "Added to your Steam library as \"x\"."); return runs && !closes ? 3 : 0;
} }
'@
        New-Text "$port\tools\steam_shortcut.py" ""; New-File "$port\ready\python\python.exe" ([IO.File]::ReadAllBytes("$tmp\python.exe"))
        $w = Window "press=16,wait"; Check ($w.caption -match '^Added to your Steam' -and [IO.File]::ReadAllText("$port\given-steam.txt") -eq "-I|add`n") "Steam: $($w.all)"
        [IO.File]::Delete("$port\given-steam.txt"); New-Text "$port\steam-runs.txt" ""
        $w = Window "press=16,wait"; Check ($w.caption -match '^Added to your Steam' -and [IO.File]::ReadAllText("$port\given-steam.txt") -eq "-I|add`n-I|add|--close-steam`n") "Steam that is running, after a yes: $($w.all)"
        # an update that brings a new inFAMOUS.exe while the old one runs: that one goes on, the old one closes
        foreach ($f in "inFAMOUS.exe", "SDL3.dll") { [IO.File]::Copy([IO.Path]::Combine([IO.Path]::GetDirectoryName($Exe), $f), "$port\$f") }
        New-Text "$port\tools\update_port.ps1" '$p = Split-Path -Parent $PSScriptRoot; [IO.File]::Move("$p\inFAMOUS.exe", "$p\old.exe"); [IO.File]::Copy("$p\ready\python\python.exe", "$p\inFAMOUS.exe"); "progress 1 Ready to play"'
        $r = Invoke-It "$port\inFAMOUS.exe" "--update", "--do", "wait", "--say", "$tmp\said.txt"
        for ($i = 0; $i -lt 50 -and -not [IO.File]::Exists("$port\updated.txt"); $i++) { Start-Sleep -Milliseconds 100 }
        Check ([IO.File]::Exists("$port\updated.txt") -and [IO.File]::ReadAllText("$port\updated.txt") -eq "--updated" -and [IO.File]::ReadAllText("$tmp\said.txt") -match 'closed: yes') "the new program goes on: $([IO.File]::ReadAllText("$tmp\said.txt")) $($r.Error)"
        $r = Invoke-It $Exe "--folder", $port, "--updated", "--say", "$tmp\said.txt"; Check ([IO.File]::ReadAllText("$tmp\said.txt") -match 'caption: Up to date') "started after an update"
        New-File "$port\recompdata\x" ([byte[]](1)); $w = Window; Check ($w.data -eq "$port\recompdata") "recompdata, when it is there: $($w.data)"
        [IO.File]::Delete("$port\tools\setup.ps1"); $w = Window; Check ($w.page -eq "broken" -and $w.broken -match 'setup\.ps1') "a file of the port is missing: $($w.all)"
        # the program's own properties: not packed, the port's version, nothing asked of Windows
        $v = [Diagnostics.FileVersionInfo]::GetVersionInfo($Exe); $is = [regex]::Match([IO.File]::ReadAllText("$repo\port\CMakeLists.txt"), 'VERSION (\d+\.\d+\.\d+) ').Groups[1].Value
        Check ($v.ProductVersion -eq $is -and $v.OriginalFilename -eq "inFAMOUS.exe") "its version: $($v.ProductVersion), the port's: $is"
        $text = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($Exe))
        foreach ($x in 'level="asInvoker"', "longPathAware", "PerMonitorV2", ">UTF-8<") { Check ($text.Contains($x)) "its manifest has $x" }
    }
} finally { if (-not $Keep) { try { [IO.Directory]::Delete($tmp, $true) } catch { Write-Host "still there: $tmp ($($_.Exception.Message))" } } }
Write-Host "$($script:done) checks, $($script:bad) wrong$(if ($Keep) { "; $tmp" })"
exit [int][bool]$script:bad
