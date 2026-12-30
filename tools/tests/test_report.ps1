# Does tools\report.ps1 take out what it says? A made-up port with made-up logs in a folder of its own; nothing of this PC's real folders is
# read but what the report asks Windows about it (processor, memory, cards). A few seconds.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\tests\test_report.ps1
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$tmp = Join-Path ([IO.Path]::GetTempPath()) "port-report-test-$PID"
$port = Join-Path $tmp "Zelda's stuff\in FAMOUS [1]"; $prof = Join-Path $tmp "Users\zelda.k"; $data = Join-Path $prof "AppData\Roaming\inFAMOUS-port"
$fails = 0
function Test-That([bool]$Is, [string]$What) { if ($Is) { "ok    $What" } else { "WRONG $What"; $script:fails++ } }
try {
    foreach ($d in "$port\tools", "$port\port", "$port\work\logs", "$port\work\debug-reports\1", "$data\logs", "$tmp\out") { [void][IO.Directory]::CreateDirectory($d) }
    Copy-Item -LiteralPath (Join-Path $root "tools\report.ps1") "$port\tools\report.ps1"
    Copy-Item -LiteralPath (Join-Path $root "port\CMakeLists.txt") "$port\port\CMakeLists.txt"
    [IO.File]::WriteAllText("$port\config.local.json", '{ "rpcs3": "Q:\\Emulation of Zelda\\RPCS3" }')
    $slash = $port.Replace("\", "/"); $twice = $port.Replace("\", "\\")
    [IO.File]::WriteAllText("$data\logs\game.log", @(
        "[boot] VFS root: $port\game\disc", "[x] $slash/assets/fonts", "[json] `"$twice\\work\\a.bin`"", "[q] Q:\Emulation of Zelda\RPCS3\dev_hdd0\home",
        "[z] D:\Zelda private\deep\file.png and E:\one.txt", "[w] C:\Windows\System32\nvoglv64.dll", "[p] C:\Program Files (x86)\Thing\a.dll", "[n] \\ZELDANAS\films\new\x.iso",
        "[cellAudio] output: Headset (Zelda Kay's AirPods)", "[cellAudio] PS3_AUDIO_DEVICE=Zelda Kay's TV: no such output, using the default. Outputs:", "[cellAudio]   Speakers of Zelda Kay",
        "mail zelda.k@mail.example.org, 192.168.1.23, 10.0.0.7, driver 32.0.15.9144, 0x004321FC", "made by zelda.k on ZELDAPC, not zeldapcx",
        "[gpu] 60.0 fps, https://github.com/llvm/llvm-project, C:\Users\Other Person\x.txt", "[cellSysutil] CheckCallback") -join "`r`n")
    [IO.File]::WriteAllText("$data\settings.ini", "PS3RECOMP_FPS_CAP=120`nPS3_AUDIO_DEVICE=Zelda Kay's TV`nSOME_TOKEN=abcdef123456`nPS3_MENU_LANG=en`n")
    [IO.File]::WriteAllText("$data\logs\game-before.log", ("first line`r`n" + (("[fill] $port\work\x`r`n") * [int](8MB / ($port.Length + 18))) + "last line of ZELDAPC`r`n"))
    [IO.File]::WriteAllText("$port\work\logs\setup.log", "Setup in $port, user $prof\Desktop`r`n")
    [IO.File]::WriteAllText("$port\work\logs\module.log", "clang $port\work\a.c`r`n")
    [IO.File]::WriteAllText("$port\work\debug-reports\1\report.txt", "at $port\work`r`n"); [IO.File]::WriteAllText("$port\work\debug-reports\1\report.png", "a picture")
    [IO.File]::WriteAllText("$data\gamedata.bin", "a save")

    $psi = New-Object Diagnostics.ProcessStartInfo (Get-Command powershell.exe).Source
    $psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$port\tools\report.ps1`" -Out `"$tmp\out`" -Data `"$data`" -NoWindow"
    $psi.UseShellExecute = $false; $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    foreach ($e in @{ USERNAME = "zelda.k"; USERDOMAIN = "ZELDAPC"; COMPUTERNAME = "ZELDAPC"; USERPROFILE = $prof; APPDATA = "$prof\AppData\Roaming"; LOCALAPPDATA = "$prof\AppData\Local" }.GetEnumerator()) { $psi.EnvironmentVariables[$e.Key] = $e.Value }
    $t0 = Get-Date; $p = [Diagnostics.Process]::Start($psi); $err = $p.StandardError.ReadToEndAsync(); $said = $p.StandardOutput.ReadToEnd(); $p.WaitForExit()
    Test-That ($p.ExitCode -eq 0) "it ends well ($('{0:N1}' -f ((Get-Date) - $t0).TotalSeconds) s) $($err.Result)"
    $zips = @(Get-ChildItem -LiteralPath "$tmp\out" -Filter *.zip)
    Test-That ($zips.Count -eq 1) "one zip"
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($zips[0].FullName); $text = @{}
    try { foreach ($e in $z.Entries) { $r = New-Object IO.StreamReader $e.Open(); $text[$e.FullName] = $r.ReadToEnd(); $r.Dispose() } } finally { $z.Dispose() }
    $have = [string[]]@($text.Keys); [Array]::Sort($have, [StringComparer]::Ordinal); $have = $have -join " "
    Test-That ($have -eq "debug-report.txt game-before.log game.log pc.txt settings.ini setup.log setup/module.log") "in it: $have"
    foreach ($n in $text.Keys | Sort-Object) {
        $left = @([regex]::Matches($text[$n], "(?i)[^\r\n]*(zelda(?!pcx)|other person|abcdef123456|192\.168|10\.0\.0\.7|$([regex]::Escape($tmp)))[^\r\n]*") | Select-Object -First 3 | ForEach-Object { $_.Value })
        Test-That (-not $left) "nothing private in $n $($left -join ' | ')"
    }
    $g = $text["game.log"]
    foreach ($k in "[boot] VFS root: <port>\game\disc", "[x] <port>/assets/fonts", "<rpcs3>\dev_hdd0", "<folder>\file.png and E:\one.txt", "C:\Windows\System32\nvoglv64.dll", "C:\Program Files (x86)\Thing\a.dll",
             "<network>\x.iso", "output: <sound device>", "PS3_AUDIO_DEVICE=<sound device>: no such output", "driver 32.0.15.9144, 0x004321FC", "made by <user> on <pc>, not zeldapcx",
             "60.0 fps, https://github.com/llvm/llvm-project, <home>\x.txt", "[cellSysutil] CheckCallback") { Test-That $g.Contains($k) "still there: $k" }
    Test-That ($text["settings.ini"].Contains("PS3RECOMP_FPS_CAP=120") -and $text["settings.ini"].Contains("PS3_MENU_LANG=en")) "the settings are there"
    $b = $text["game-before.log"]
    Test-That ($b.StartsWith("first line") -and $b.Contains("last line of <pc>") -and $b.Contains("MB left out here")) "a long log: its start and its end"
    Test-That ($text["pc.txt"] -match '(?m)^port: \d+\.\d+\.\d+ ' -and $text["pc.txt"] -match '(?m)^processor: (?!unknown)' -and $text["pc.txt"] -match '(?m)^graphics: (?!unknown)') "pc.txt knows the version, the processor and the card"
    if (-not $g.Contains("<port>\game")) { $g }
} finally { if ([IO.Directory]::Exists($tmp)) { [IO.Directory]::Delete($tmp, $true) } }
if ($fails) { "$fails wrong"; exit 1 }
"all right"; exit 0
