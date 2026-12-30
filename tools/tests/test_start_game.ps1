# tools\start_game.ps1 with a made-up game: folders with all kinds of names, saves from everywhere, missing files, a restart
# asked for by the game. Starts no game and touches no file of the player: a small program that writes down what it was given
# stands in for it, and APPDATA and LOCALAPPDATA point into a temporary folder.
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\tests\test_start_game.ps1
$ErrorActionPreference = "Stop"
$tools = Split-Path -Parent $PSScriptRoot; $repo = Split-Path -Parent $tools
. (Join-Path $tools "safe_paths.ps1"); . (Join-Path $tools "player_saves.ps1")
$tmp = Join-Path ([IO.Path]::GetTempPath()) "i1$PID"
$links = @(Get-LinkFolders | ForEach-Object { $_; Split-Path -Parent $_ } | Where-Object { [IO.Directory]::Exists($_) })     # there before: they stay
$script:bad = 0; $script:done = 0
function Check([bool]$Ok, [string]$What) { $script:done++; if (-not $Ok) { $script:bad++; Write-Host "WRONG: $What" -ForegroundColor Red } }
function New-Folder([string]$P) { [void][IO.Directory]::CreateDirectory($P); $P }
function New-File([string]$P, [byte[]]$Bytes) { [void](New-Folder (Split-Path -Parent $P)); [IO.File]::WriteAllBytes($P, $Bytes) }
$arabic = -join ([char[]](0x0639, 0x0644, 0x064A)); $umlauts = -join ([char[]](0xC4, 0x20, 0xF6, 0xDF))

$stub = Join-Path (New-Folder $tmp) "stub.exe"
Add-Type -OutputAssembly $stub -OutputType WindowsApplication -TypeDefinition @'
using System; using System.IO; using System.Text; using System.Collections;
class Stub {
    static int Main(string[] a) {
        string data = Environment.GetEnvironmentVariable("PS3_GAMEDATA_ROOT") ?? ".";
        var b = new StringBuilder("elf=" + (a.Length > 0 ? a[0] : "") + "\n" + "elf there=" + (a.Length > 0 && File.Exists(a[0])) + "\ncwd=" + Environment.CurrentDirectory + "\n");
        foreach (DictionaryEntry e in Environment.GetEnvironmentVariables()) b.Append(e.Key + "=" + e.Value + "\n");
        File.AppendAllText(Path.Combine(data, "given.txt"), b + "END\n");
        if (a.Length > 0 && a[0] == "--prepare-shaders") {
            bool there = a.Length == 2 && File.Exists(a[1]);
            Console.Out.WriteLine("SHADERS 1 2"); Console.Error.WriteLine("prep err"); Console.Out.WriteLine("SHADERS 2 2");
            if (File.Exists(Path.Combine(data, "noshaders.txt"))) { Console.Out.WriteLine("made up reason"); return 5; }
            return there ? 0 : 9;
        }
        Console.Out.WriteLine("said out"); Console.Error.WriteLine("said err");
        string codes = Path.Combine(data, "codes.txt");
        if (!File.Exists(codes)) return 0;
        string[] l = File.ReadAllLines(codes); if (l.Length == 0) return 0;
        File.WriteAllLines(codes, new ArraySegment<string>(l, 1, l.Length - 1));
        if (l[0] == "sleep") { System.Threading.Thread.Sleep(4000); return 0; }
        return unchecked((int)Convert.ToUInt32(l[0], 16));
    }
}
'@

# a port folder that has all the start looks for, with nothing of the game in it
function New-Port([string]$At) {
    foreach ($f in "tools\start_game.ps1", "tools\player_text.ps1", "tools\safe_paths.ps1", "tools\player_saves.ps1", "Play inFAMOUS.cmd", "RecompLauncher.cmd", "tools\recomplauncher.ps1") { New-File (Join-Path $At $f) ([IO.File]::ReadAllBytes((Join-Path $repo $f))) }
    $elf = [byte[]](1..200)
    New-File (Join-Path $At "eboot\EBOOT.elf") $elf
    $t = [IO.File]::ReadAllText((Join-Path $repo "titles\BCUS98119.json"))
    $t = $t -replace '"eboot_elf_sha256": "[0-9a-f]+"', "`"eboot_elf_sha256`": `"$(Get-FileSha (Join-Path $At 'eboot\EBOOT.elf'))`""
    $t = $t -replace '"bytes": \d+', '"bytes": 8'
    New-File (Join-Path $At "titles\BCUS98119.json") ([Text.Encoding]::UTF8.GetBytes($t))
    New-File (Join-Path $At "work\port\build\InfamousRecomp.exe") ([IO.File]::ReadAllBytes($stub))
    foreach ($f in "SDL3.dll", "InfamousGame.dll") { New-File (Join-Path $At "work\port\build\$f") $elf }
    New-File (Join-Path $At "game\disc\PS3_GAME\PARAM.SFO") $elf
    foreach ($a in ($t | ConvertFrom-Json).archives) { New-File (Join-Path $At ("game\disc\PS3_GAME\USRDIR\" + $a.path.Replace("/", "\"))) ([Text.Encoding]::ASCII.GetBytes("PSAR....")) }
    $At
}
function New-Save([string]$In, [string]$Name, [byte]$Mark, [datetime]$When, [switch]$Encrypted) {
    $d = Join-Path $In $Name
    New-File (Join-Path $d "STATE") ([byte[]]$(if ($Encrypted) { 9, 9, 9, 9, $Mark } else { 0, 0, 0, 0x2E, $Mark }))
    New-File (Join-Path $d "PARAM.SFO") ([byte[]](0, 0x50, 0x53, 0x46, $Mark))
    foreach ($f in "STATE", "PARAM.SFO") { [IO.File]::SetLastWriteTime((Join-Path $d $f), $When) }
}
# starts the port at $At for a player whose folders are in $User; -Cmd: through "Play inFAMOUS.cmd"; -Launcher: as RecompLauncher does
function Start-Port([string]$At, [string]$User, [string[]]$More = @(), [switch]$Cmd, [switch]$Launcher, [switch]$NoWaiting) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    if ($Cmd -or $Launcher) {
        $psi.FileName = Join-Path $env:SystemRoot "System32\cmd.exe"; $psi.Arguments = if ($Launcher) { '/d /v:off /s /c ""%T_CMD%" --play"' } else { '/d /v:off /s /c ""%T_CMD%""' }
        $psi.EnvironmentVariables["T_CMD"] = Join-Path $At $(if ($Launcher) { "RecompLauncher.cmd" } else { "Play inFAMOUS.cmd" })
        if ($Launcher) { $psi.EnvironmentVariables["RECOMPLAUNCHER"] = "1"; $psi.EnvironmentVariables["RECOMPLAUNCHER_MODE"] = "bigpicture"; $psi.EnvironmentVariables["RECOMPLAUNCHER_DATA"] = Join-Path $At "recompdata" }
    } else {
        $psi.FileName = Join-Path $env:SystemRoot "System32\WindowsPowerShell\v1.0\powershell.exe"
        $psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$(Join-Path $At 'tools\start_game.ps1')`" $(@($More | ForEach-Object { if ($_ -like '-*') { $_ } else { '"' + $_ + '"' } }) -join ' ')"
    }
    $psi.EnvironmentVariables["APPDATA"] = New-Folder (Join-Path $User "Roaming")
    $psi.EnvironmentVariables["LOCALAPPDATA"] = New-Folder (Join-Path $User "Local")
    $psi.EnvironmentVariables["ProgramData"] = New-Folder (Join-Path $tmp "pd")
    $psi.EnvironmentVariables["PAD_SCRIPT"] = "w5:0x4000"; $psi.EnvironmentVariables["PS3_AUDIO_VOLUME"] = "15"
    $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
    $psi.RedirectStandardInput = $true; $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    $p = [Diagnostics.Process]::Start($psi); $p.StandardInput.Close()
    if ($NoWaiting) { return $p }
    $e = $p.StandardError.ReadToEndAsync(); $o = $p.StandardOutput.ReadToEnd(); $p.WaitForExit()
    $port = if ([IO.Directory]::Exists((Join-Path $At "recompdata"))) { Join-Path $At "recompdata" } else { Join-Path $User "Roaming\inFAMOUS-port" }
    $given = Join-Path $port "gamedata\given.txt"
    [pscustomobject]@{ Code = $p.ExitCode; Text = $o + $e.Result; Data = $port; Saves = Join-Path $port "gamedata\dev_hdd0\home\00000001\savedata"
        Given = $(if ([IO.File]::Exists($given)) { [IO.File]::ReadAllText($given) } else { "" }) }
}

try {
    # 1. folder names; the first through the .cmd as well
    $n = 0
    foreach ($name in "plain", "with space (x86)", "a & b [BCUS98119] 100% ^!x! ;,=", $umlauts, "Spiele $arabic", ("long " + "x" * 120)) {
        $n++
        $at = New-Port (Join-Path $tmp "p$n\$name"); $user = Join-Path $tmp "u$n\$name"
        $r = Start-Port $at $user -Cmd
        Check ($r.Code -eq 0 -and $r.Given -match 'elf there=True') "a port in '$name' starts: $($r.Text)"
        $paths = @([regex]::Matches($r.Given, '(?m)^(elf|PS3_VFS_ROOT|PS3_HDD0_ROOT|PS3_GAMEDATA_ROOT|PS3_OVERLAY_INI|PS3RECOMP_VK_SHADER_CACHE)=(.*)$'))
        Check ($paths.Count -eq 6) "all folders are given ('$name'): $($paths.Count)"
        foreach ($m in $paths) { Check (Test-Ascii $m.Groups[2].Value.Trim()) "the game can open $($m.Groups[1].Value) ('$name'): $($m.Groups[2].Value)" }
        Check ($r.Given.Contains("cwd=$($r.Data)")) "it runs in the player's folder ('$name')"        # (.NET shows the long name)
        Check ($r.Given -notmatch 'PAD_SCRIPT=' -and $r.Given -notmatch 'PS3_AUDIO_VOLUME=') "a test's variables stay out ('$name')"
        Check ($r.Given -match 'PS3_LAUNCHER_RESTART=1' -and $r.Given -match 'PS3RECOMP_VK_WINDOW=1') "the window and the restart are asked for ('$name')"
        Check ([IO.File]::ReadAllText((Join-Path $r.Data "logs\game.log")) -match 'said err' -and [IO.File]::ReadAllText((Join-Path $r.Data "logs\game-out.log")) -match 'said out') "both logs are written ('$name')"
        Check ($r.Text -match 'starts from the beginning') "without a save it says that a new game starts ('$name')"
        Check ([IO.File]::Exists((Join-Path $at "import-saves\README.txt"))) "the folder for saves is made ('$name')"
        Check ($r.Text -notmatch 'copies about' -and [IO.Directory]::Exists((Join-Path $at "game\dev_hdd0\game\BCUS98119\USRDIR"))) "the folder of the game's own files is made, and no copy is announced ('$name')"
        Check ($r.Text -notmatch 'dev_flash|system software|firmware') "it starts without the system software's files ('$name')"
    }

    # what a player sends: no user's folder in start.log (here the temporary folder stands for it)
    $own = $env:USERPROFILE; $env:USERPROFILE = $tmp
    try { $r = Start-Port (New-Port (Join-Path $tmp "h\port")) (Join-Path $tmp "h\user") } finally { $env:USERPROFILE = $own }
    $said = [IO.File]::ReadAllText((Join-Path $r.Data "logs\start.log"))
    Check ($said.Contains("<home>\h\port") -and $said -match 'PS3_OVERLAY_INI=<home>\\' -and -not $said.Contains($tmp)) "start.log names the user's folder: $said"
    Check ($r.Given -match 'PS3_LAUNCHER_PID=\d+' -and $r.Given -match 'PS3_LOG_MAX_MB=\d+') "the game knows its launcher and the log's limit"

    # 2. the game's own wish to start again, an error, a second start while it runs
    $at = New-Port (Join-Path $tmp "q\port"); $user = Join-Path $tmp "q\user"
    $codes = Join-Path (New-Folder (Join-Path $user "Roaming\inFAMOUS-port\gamedata")) "codes.txt"
    [IO.File]::WriteAllLines($codes, [string[]]("0x52455354", "0x52455354", "0"))
    $r = Start-Port $at $user
    Check ($r.Code -eq 0 -and @([regex]::Matches($r.Given, '(?m)^END')).Count -eq 3) "two restarts asked for: started three times"
    New-File (Join-Path $at "game\dev_hdd0\game\BCUS98119\USRDIR\ne.bv") ([byte[]](1..110))
    [IO.File]::WriteAllLines($codes, [string[]]("0xC0000005"))
    $r = Start-Port $at $user
    Check ($r.Text -notmatch '1\.2 GB') "no word about installing when that is done: $($r.Text)"
    Check ($r.Code -eq 1 -and $r.Text -match '0xC0000005' -and $r.Text -notmatch 'CategoryInfo|line:\d') "a crash is said in words: $($r.Text)"
    [IO.File]::WriteAllLines($codes, [string[]]("sleep"))
    $p = Start-Port $at $user -NoWaiting
    $log = Join-Path $r.Data "logs\start.log"; $end = (Get-Date).AddSeconds(15)
    while ((Get-Date) -lt $end -and [IO.File]::Exists($codes) -and [IO.File]::ReadAllText($codes)) { Start-Sleep -Milliseconds 100 }
    $r = Start-Port $at $user
    Check ($r.Code -eq 1 -and $r.Text -match 'running already') "a second start while the game runs: $($r.Text)"
    $p.WaitForExit()

    # the shaders alone: no game, no saves, no word about them; a reason of the program is passed on
    $prepUser = Join-Path $tmp "q\user & 2"
    $r = Start-Port $at $prepUser @("-PrepareShaders")
    Check ($r.Code -eq 0 -and $r.Text -match 'graphics card are ready' -and $r.Text -notmatch 'no save yet|Starting inFAMOUS') "-PrepareShaders: $($r.Text)"
    Check ($r.Given -match 'elf=--prepare-shaders' -and [IO.File]::ReadAllText((Join-Path $r.Data "logs\shaders.log")) -match 'prep err' -and -not [IO.File]::Exists((Join-Path $r.Data "logs\game.log"))) "it has a log of its own"
    New-File (Join-Path $r.Data "gamedata\noshaders.txt") ([byte[]](1))
    $r = Start-Port $at $prepUser @("-PrepareShaders")
    Check ($r.Code -eq 5 -and $r.Text -match 'made up reason' -and $r.Text -notmatch 'CategoryInfo|line:\d') "shaders that cannot be made: $($r.Text)"
    [IO.File]::WriteAllLines($codes, [string[]]("1"))                 # (the stand-in never says the engine's first words)
    $r = Start-Port $at $user
    Check ($r.Code -eq 1 -and $r.Text -match 'Windows did not start the game: said err' -and $r.Text -match 'antivirus') "a program that Windows holds back: $($r.Text)"
    [IO.File]::WriteAllLines($codes, [string[]]("0xC0000135"))
    $r = Start-Port $at $user; Check ($r.Code -eq 1 -and $r.Text -match 'missing or was taken away') "a file beside the program is gone: $($r.Text)"
    # out of the zip alone, without the port's other files
    $lone = Join-Path $tmp "z\Temp1_port (1).zip"; New-File (Join-Path $lone "Play inFAMOUS.cmd") ([IO.File]::ReadAllBytes((Join-Path $repo "Play inFAMOUS.cmd")))
    $r = Start-Port $lone (Join-Path $tmp "z\user") -Cmd; Check ($r.Code -eq 1 -and $r.Text -match 'Unpack the whole zip' -and $r.Text -notmatch 'execution policy') "started inside the zip: $($r.Text)"

    # 3. saves
    $f = ([IO.File]::ReadAllText((Join-Path $repo "titles\BCUS98119.json")) | ConvertFrom-Json).saves
    $day = [datetime]"2026-01-02 03:04:05"
    $rp = Join-Path $tmp "RPCS3 [1]"; $theirs = Join-Path $rp "dev_hdd0\home\00000001\savedata"
    New-Save $theirs "$($f.prefix)0" 1 $day; New-Save $theirs "$($f.prefix)3" 2 $day.AddDays(1); New-Save $theirs "BLES00000_OTHER_0" 3 $day
    New-Save (Join-Path $rp "dev_hdd0\home\00000002\savedata") "$($f.prefix)0" 4 $day.AddDays(2)
    $at = New-Port (Join-Path $tmp "s\port"); $user = Join-Path $tmp "s\user"
    [IO.File]::WriteAllText((Join-Path $at "config.local.json"), (@{ rpcs3 = $rp } | ConvertTo-Json))
    $r = Start-Port $at $user
    Check ($r.Code -eq 0 -and -not @(Find-Saves $r.Saves $f).Count) "nobody answers: nothing is copied, the game starts"
    $r = Start-Port $at $user @("-Answer", "yes")
    $have = @(Find-Saves $r.Saves $f | Sort-Object Name)
    Check ($have.Count -eq 2 -and [IO.File]::ReadAllBytes((Join-Path $have[0].Path "STATE"))[4] -eq 4) "RPCS3's saves are copied, the newest of each name: $($r.Text)"
    Check ($have.Count -eq 2 -and $have[1].When -eq $day.AddDays(1)) "a copied save keeps its time"
    Check (@(Find-Saves $rp $f).Count -eq 3) "RPCS3 keeps its own"
    $r = Start-Port $at $user
    Check ($r.Text -notmatch 'RPCS3 has') "the question comes once"
    $drop = Join-Path $at "import-saves"
    New-Save (Join-Path $drop "from a stick\PS3\SAVEDATA") "$($f.prefix)3" 7 $day; New-Save $drop "$($f.prefix)5" 8 $day -Encrypted
    New-Save $drop ("BCES00220" + $f.prefix.Substring(9) + "1") 9 $day
    New-Save $drop "$($f.prefix)123" 12 $day; New-Save $drop "$($f.missions)14" 13 $day; New-Save $drop "$($f.prefix)COPY" 14 $day      # what the port itself adds; the last one is none
    $r = Start-Port $at $user
    Check ([IO.File]::ReadAllBytes((Join-Path $r.Saves "$($f.prefix)3\STATE"))[4] -eq 7) "a save in import-saves is copied in: $($r.Text)"
    Check ($r.Text -match 'encrypted' -and $r.Text -match 'another edition' -and @(Find-Saves $r.Saves $f).Count -eq 4) "an encrypted save and one of another edition are not"
    $kept = @(Find-Saves (Join-Path $r.Data "saves-backup") $f | Where-Object { [IO.File]::ReadAllBytes((Join-Path $_.Path "STATE"))[4] -eq 2 })
    Check ($kept.Count -ge 1) "the save it replaced is in the backups"
    New-Save $r.Saves "$($f.prefix)3" 11 (Get-Date)                    # the player played on
    $r = Start-Port $at $user
    Check ([IO.File]::ReadAllBytes((Join-Path $r.Saves "$($f.prefix)3\STATE"))[4] -eq 11) "and it is copied in only once"
    $r = Start-Port $at $user @("-ImportSaves", (Join-Path $theirs "$($f.prefix)3"))
    Check ([IO.File]::ReadAllBytes((Join-Path $r.Saves "$($f.prefix)3\STATE"))[4] -eq 2) "-ImportSaves takes one save folder: $($r.Text)"
    $r = Start-Port $at $user @("-ImportSaves", (Join-Path $tmp "nowhere"))
    Check ($r.Code -eq 1 -and $r.Text -match 'no folder') "-ImportSaves with a folder that is not there"
    # taken out of import-saves and put back: meant to be copied again
    $drop = Join-Path $at "import-saves"
    foreach ($d in [IO.Directory]::GetDirectories($drop)) { [IO.Directory]::Move($d, (Join-Path $tmp ("s\aside " + (Split-Path -Leaf $d)))) }
    New-Save $r.Saves "$($f.prefix)3" 12 (Get-Date); $r = Start-Port $at $user
    Check ([IO.File]::ReadAllBytes((Join-Path $r.Saves "$($f.prefix)3\STATE"))[4] -eq 12) "nothing comes in from an empty import-saves"
    foreach ($d in [IO.Directory]::GetDirectories((Join-Path $tmp "s"), "aside *")) { [IO.Directory]::Move($d, (Join-Path $drop (Split-Path -Leaf $d).Substring(6))) }
    $r = Start-Port $at $user
    Check ([IO.File]::ReadAllBytes((Join-Path $r.Saves "$($f.prefix)3\STATE"))[4] -ne 12) "a save that was put back is copied in again: $($r.Text)"
    # a save that a power cut damaged: its newest good copy, when the player wants it
    New-Save $r.Saves "$($f.prefix)3" 13 (Get-Date); $r = Start-Port $at $user
    New-Save $r.Saves "$($f.prefix)3" 14 (Get-Date) -Encrypted
    $r = Start-Port $at $user @("-Answer", "no")
    Check ($r.Code -eq 0 -and $r.Text -match 'cannot be used' -and [IO.File]::ReadAllBytes((Join-Path $r.Saves "$($f.prefix)3\STATE"))[4] -eq 14) "a damaged save is named, and left when the player says so: $($r.Text)"
    [IO.File]::Delete((Join-Path $r.Saves "$($f.prefix)3\PARAM.SFO"))
    $r = Start-Port $at $user @("-Answer", "yes")
    Check ($r.Text -match 'in its place' -and [IO.File]::ReadAllBytes((Join-Path $r.Saves "$($f.prefix)3\STATE"))[4] -eq 13) "the newest good copy takes its place: $($r.Text)"

    # files that another program holds: the game starts, and it is said what was left out
    $kept = @([IO.Directory]::GetDirectories((Join-Path $r.Data "saves-backup"))).Count
    New-Save $r.Saves "$($f.prefix)4" 15 (Get-Date)
    $h = [IO.File]::Open((Join-Path $r.Saves "$($f.prefix)4\STATE"), "Open", "Read", "None")
    try { $s = Start-Port $at $user @("-Answer", "no") } finally { $h.Close() }
    Check ($s.Code -eq 0 -and $s.Text -match 'No new backup' -and $s.Text -notmatch 'CategoryInfo|line:\d') "a save held by another program does not stop the start: $($s.Text)"
    Check (@([IO.Directory]::GetDirectories((Join-Path $r.Data "saves-backup"))).Count -eq $kept) "no half backup is left"
    Check ([IO.File]::ReadAllBytes((Join-Path $r.Saves "$($f.prefix)4\STATE"))[4] -eq 15) "the held save is as it was"
    $list = Join-Path $r.Data "imported-saves.txt"; if (-not [IO.File]::Exists($list)) { [IO.File]::WriteAllText($list, "") }
    $h = [IO.File]::Open($list, "Open", "Read", "None")
    try { $s = Start-Port $at $user @("-Answer", "no") } finally { $h.Close() }
    Check ($s.Code -eq 0 -and $s.Text -match 'could not look through the saves' -and $s.Text -notmatch 'CategoryInfo|line:\d') "a held list of copied saves does not stop the start: $($s.Text)"

    foreach ($i in 1..25) { New-Save $r.Saves "$($f.prefix)1" $i $day.AddMinutes($i); [void](Backup-Saves $r.Saves (Join-Path $r.Data "saves-backup")) }
    Check (@([IO.Directory]::GetDirectories((Join-Path $r.Data "saves-backup"))).Count -eq 20) "the newest 20 backups stay"

    # RecompLauncher: the player's files in its folder, fullscreen from its big picture mode, and codes that say what it was
    $at = New-Port (Join-Path $tmp "l\a & b $umlauts"); $user = Join-Path $tmp "l\user"
    $r = Start-Port $at $user -Launcher
    Check ($r.Code -eq 0 -and $r.Given -match 'elf there=True' -and $r.Given -match '(?m)^PS3RECOMP_VK_FULLSCREEN=1' -and [IO.File]::Exists((Join-Path $at "recompdata\logs\start.log"))) "RecompLauncher starts it: $($r.Code) $($r.Text)"
    Check ([IO.Directory]::Exists((Join-Path $at "recompdata\shader_cache")) -and -not @([IO.Directory]::GetFileSystemEntries((Join-Path $user "Roaming"))).Count) "nothing of it is anywhere else"
    $r = Start-Port $at $user; Check ($r.Code -eq 0 -and @([regex]::Matches($r.Given, '(?m)^END')).Count -eq 2 -and -not [IO.Directory]::Exists((Join-Path $user "Roaming\inFAMOUS-port"))) "started by hand it has the same files: $($r.Text)"
    [IO.File]::WriteAllLines((Join-Path $r.Data "gamedata\codes.txt"), [string[]]@("C0000005", "4", "2"))
    foreach ($c in 81, 77, 82) { $r = Start-Port $at $user -Launcher; Check ($r.Code -eq $c) "the game's end becomes $c for the launcher: $($r.Code) $($r.Text)" }
    [IO.File]::Delete((Join-Path $at "work\port\build\InfamousGame.dll")); $r = Start-Port $at $user -Launcher; Check ($r.Code -eq 83) "a part was taken away: $($r.Code)"
    foreach ($x in "InfamousRecomp.exe", "SDL3.dll") { [IO.File]::Delete((Join-Path $at "work\port\build\$x")) }; $r = Start-Port $at $user -Launcher; Check ($r.Code -eq 80) "not built: $($r.Code)"
    [IO.File]::Delete((Join-Path $at "tools\start_game.ps1")); $r = Start-Port $at $user -Launcher; Check ($r.Code -eq 70) "files of the port are gone: $($r.Code)"

    # 4. what is missing is said by name
    foreach ($c in @("work\port\build\InfamousRecomp.exe", "InfamousRecomp.exe"), @("work\port\build\InfamousGame.dll", "InfamousGame.dll"), @("eboot\EBOOT.elf", "EBOOT.elf"),
                   @("game\disc\PS3_GAME\PARAM.SFO", "PS3_GAME"), @("game\disc\PS3_GAME\USRDIR\cache\psarc\install1\infamous1.psarc_s", "infamous1.psarc_s")) {
        $at = New-Port (Join-Path $tmp "m\port"); [IO.File]::Delete((Join-Path $at $c[0]))
        $r = Start-Port $at (Join-Path $tmp "m\user")
        Check ($r.Code -eq 1 -and $r.Text.Contains($c[1]) -and -not $r.Given -and $r.Text -notmatch 'CategoryInfo|line:\d') "without $($c[0]): $($r.Text)"
    }
    $at = New-Port (Join-Path $tmp "m\port"); New-File (Join-Path $at "eboot\EBOOT.elf") ([byte[]](5, 5))
    $r = Start-Port $at (Join-Path $tmp "m\user"); Check ($r.Code -eq 1 -and $r.Text -match 'European disc 1\.00') "another edition's program: $($r.Text)"
    $at = New-Port (Join-Path $tmp "m\port"); New-File (Join-Path $at "game\disc\PS3_GAME\USRDIR\cache\psarc\install1\infamous1.psarc_s") ([byte[]](5..20))
    $r = Start-Port $at (Join-Path $tmp "m\user"); Check ($r.Code -eq 1 -and $r.Text -match 'encrypted') "encrypted game files: $($r.Text)"
    $at = New-Port (Join-Path $tmp "m\port"); New-File (Join-Path $at "game\disc\PS3_GAME\USRDIR\cache\psarc\install2\infamous2.psarc_s") ([Text.Encoding]::ASCII.GetBytes("PSAR."))
    $r = Start-Port $at (Join-Path $tmp "m\user"); Check ($r.Code -eq 1 -and $r.Text -match 'not whole') "a game file that was cut off: $($r.Text)"
    $at = New-Port (Join-Path $tmp "m\port"); [IO.File]::WriteAllText((Join-Path $at "config.local.json"), "{ not json")
    $r = Start-Port $at (Join-Path $tmp "m\user"); Check ($r.Code -eq 0 -and $r.Given -match 'elf there=True' -and $r.Text -match 'not valid JSON.*config.local.json' -and $r.Text -notmatch 'CategoryInfo|line:\d') "a broken config.local.json is named, and the game starts: $($r.Text)"
    foreach ($t in "", "5", "[]", "null") {
        [IO.File]::WriteAllText((Join-Path $at "config.local.json"), $t)
        $r = Start-Port $at (Join-Path $tmp "m\user"); Check ($r.Code -eq 0 -and $r.Text -notmatch 'CategoryInfo|line:\d') "config.local.json with '$t' in it: $($r.Text)"
    }
    Remove-Item -LiteralPath (Join-Path $at "config.local.json")
    [IO.Directory]::Move((Join-Path $at "game\disc"), (Join-Path $tmp "m\disc elsewhere [1]"))
    New-Junction (Join-Path $at "game\disc") (Join-Path $tmp "m\disc elsewhere [1]")
    $r = Start-Port $at (Join-Path $tmp "m\user"); Check ($r.Code -eq 0) "the game folder as a link: $($r.Text)"
    [IO.Directory]::Move((Join-Path $tmp "m\disc elsewhere [1]"), (Join-Path $tmp "m\moved"))
    $r = Start-Port $at (Join-Path $tmp "m\user"); Check ($r.Code -eq 1 -and $r.Text -match 'not where it was') "the game folder was moved: $($r.Text)"
    Remove-Junction (Join-Path $at "game\disc")

    # 5. the tests' lock: the player waits for a test that runs, and is first in the queue
    $l = Join-Path $tmp "l\lockhome"; New-File (Join-Path $l "tools\lock.ps1") ([byte[]]@()); [void](New-Folder (Join-Path $l "work"))
    $at = New-Port (Join-Path $tmp "l\port"); $user = Join-Path $tmp "l\user"
    [IO.File]::WriteAllText((Join-Path $at "config.local.json"), (@{ lock = Join-Path $l "tools\lock.ps1" } | ConvertTo-Json))
    $held = [IO.File]::Open((Join-Path $l "work\game.lock"), "OpenOrCreate", "ReadWrite", "None")
    $p = Start-Port $at $user -NoWaiting; Start-Sleep -Seconds 5
    Check (-not $p.HasExited -and @([IO.Directory]::GetFiles((Join-Path $l "work\game.lock.queue"), "00000000000000000_*.t")).Count -eq 1) "the start waits for the lock"
    $held.Close(); $p.WaitForExit()
    Check ($p.ExitCode -eq 0 -and -not @([IO.Directory]::GetFiles((Join-Path $l "work\game.lock.queue"))).Count) "and goes on when it is free"
    $held = [IO.File]::Open((Join-Path $l "work\game.lock"), "OpenOrCreate", "ReadWrite", "None")
    $r = Start-Port $at $user @("-NoWait"); $held.Close(); Check ($r.Code -eq 0) "-NoWait does not wait"

    # 6. folders
    $real = [IO.FileAttributes]"Directory, ReparsePoint"
    Check (-not (Test-Link ([pscustomobject]@{ Attributes = $real; LinkType = $null })) -and (Test-Link ([pscustomobject]@{ Attributes = $real; LinkType = "Junction" })) -and
           -not (Test-Link ([pscustomobject]@{ Attributes = [IO.FileAttributes]"Archive"; LinkType = "HardLink" })) -and -not (Test-Link $null)) "what lies in OneDrive is no link"
    Check (-not (Test-PortFolder "C:\Games\inFAMOUS") -and -not (Test-PortFolder $tmp) -and (Test-PortFolder "\\nas\games\port") -match 'network drive' -and
           (Test-PortFolder "$env:ProgramFiles\port") -match 'administrator' -and -not (Test-PortFolder "$env:ProgramFiles port") -and
           (Test-PortFolder "C:\Users\x\AppData\Local\Temp\Rar`$EXa1.2\port") -match 'Unpack' -and (Test-PortFolder "C:\x\Temp1_port.zip\port") -match 'Unpack') "where the port cannot live"
    $was = $env:OneDrive; $env:OneDrive = "$tmp\One Drive"
    Check ((Get-CloudFolder "$tmp\one drive\Desktop\port") -and -not (Get-CloudFolder "$tmp\One Drive 2\port")) "a folder in OneDrive"
    $env:OneDrive = $was

    # a link with a plain name
    $env:LOCALAPPDATA = New-Folder (Join-Path $tmp "k"); $odd = New-Folder (Join-Path $tmp "[$arabic] & x")
    $a = Get-PlainLink $odd 110; $b = Get-PlainLink $odd 110
    Check ($a -and $a -eq $b -and (Test-Junction $a)) "one link for one folder: '$a' '$b'"
    if ($a) { New-File (Join-Path $odd "in.txt") ([byte[]](1)); Check ([IO.File]::Exists((Join-Path $a "in.txt"))) "it leads there"
              Remove-Junction $a; Check ([IO.File]::Exists((Join-Path $odd "in.txt"))) "taking it away leaves the folder" }
} finally {
    Remove-LinksInto $tmp $links
    # links first, as links: what they point to is not theirs to delete
    Get-ChildItem -LiteralPath $tmp -Recurse -Directory -Force -Attributes ReparsePoint -ErrorAction SilentlyContinue | ForEach-Object { [IO.Directory]::Delete($_.FullName, $false) }
    try { [IO.Directory]::Delete($tmp, $true) } catch { Write-Host "left behind: $tmp ($($_.Exception.Message))" }
}
"$($script:done - $script:bad) of $($script:done) checks passed"
exit [int]($script:bad -gt 0)
