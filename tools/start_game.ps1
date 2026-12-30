# Starts the game for a player ("Play inFAMOUS.cmd"). Not a test: sound on, the game's own window, no test switches, and the
# built-in default for everything that is not a folder. Tests have tools\run.ps1 and folders of their own.
#   -Fullscreen              this time in fullscreen (else as F2 > Display says)
#   -ImportSaves <folder>    copy the saves in this folder (or below it) in, then start
#   -Answer yes|no           the answer to the question about saves from RPCS3, for whoever starts this without a keyboard
#   -NoWait                  do not wait for a test run that is going on this PC
#   -KeepEnvironment         leave the PS3_... variables of the caller in place (they are taken out otherwise)
#   -PrepareShaders          do not play: make the shaders for this PC's graphics card now, with all processors (Setup's last
#                            step; also of use after a new graphics driver). Without it the first start does that at its title
#
# The player's own files:
#   %APPDATA%\inFAMOUS-port\settings.ini      what the menu (F2) changes
#                           input.toml        the controls, written when the menu changes them
#                           gamedata\         saves and trophies, laid out as on the console
#                           saves-backup\     a copy of the saves before each start that finds them changed, the newest 20
#                           logs\             start.log (this script), game.log and game-out.log (the last run of the game),
#                                             game-before.log (the run before it), shaders.log (-PrepareShaders)
#   %LOCALAPPDATA%\inFAMOUS-port\shader_cache made for this PC's graphics card; can be deleted, it is made again
#   import-saves\ beside the .cmd             saves put there are copied in at the next start, each one once
# Installed by RecompLauncher, all of them but the last lie in the port's folder instead: in recompdata, the launcher's RECOMPLAUNCHER_DATA. And
# a start that fails ends with one of recomplauncher.json's "exit_codes".
param(
    [switch]$Fullscreen,
    [string]$ImportSaves = "",
    [ValidateSet("", "yes", "no")][string]$Answer = "",
    [switch]$NoWait,
    [switch]$KeepEnvironment,
    [switch]$PrepareShaders
)
$ErrorActionPreference = "Stop"
# Under AppLocker or App Control Windows gives scripts a small language without .NET: the first error would say so in riddles
if ($ExecutionContext.SessionState.LanguageMode -ne "FullLanguage") {
    Write-Host "The administrator of this PC lets no script work here (AppLocker or App Control: PowerShell runs in $($ExecutionContext.SessionState.LanguageMode)). The port can only be used on this PC when they allow it."
    exit 1
}
$root = Split-Path -Parent $PSScriptRoot
$restart = 0x52455354                       # the game's exit status when its menu asks for a new start (cellSysutil.h)
$update = 0x55504454                        # ... and when it asks for the update
# An update that was cut off has left files of two versions here: the one from before comes back, and this script begins again. (With -PrepareShaders
# the update itself calls: it is at work.)
if (-not $PrepareShaders -and [IO.File]::Exists((Join-Path $root "work\update\before\going.txt"))) {
    & (Join-Path $root "work\update\before\update_port.ps1") -Root $root -Undo
    if (-not $LASTEXITCODE) { & $PSCommandPath @PSBoundParameters; exit $LASTEXITCODE }
    if ($LASTEXITCODE -eq 69) { Write-Host "An update is at work in this folder. The game can be started when it has ended." }
    exit 1
}
foreach ($f in "player_text.ps1", "safe_paths.ps1", "player_saves.ps1") {
    if (-not [IO.File]::Exists((Join-Path $PSScriptRoot $f))) { Write-Host "A part of the port is missing: $(Join-Path $PSScriptRoot $f)"; exit 1 }
    . (Join-Path $PSScriptRoot $f)
}

function Test-GameFiles($Title) {
    $again = if ([IO.File]::Exists((Join-Path $root "Setup.cmd"))) { "Run Setup.cmd in $root" } else { "Build the game first (tools\rebuild.py)" }
    $build = Join-Path $root "work\port\build"
    $gone = @("InfamousRecomp.exe", "SDL3.dll" | Where-Object { -not [IO.File]::Exists((Join-Path $build $_)) })
    if (-not ("InfamousGame.dll", "InfamousGame_v2.dll" | Where-Object { [IO.File]::Exists((Join-Path $build $_)) })) { $gone += "InfamousGame.dll" }
    if ($gone.Count -ge 3) { Stop-Start "The game is not built yet: there is no program in $build.", "$again." -Code 80 }
    if ($gone.Count) {
        Stop-Start "A part of the game is missing in ${build}: $($gone -join ', ').",
                   "Antivirus programs sometimes remove a program that was built on this PC. Look at what yours has put away,",
                   "let it leave this folder alone, and then: $again." -Code 83
    }
    $elf = Join-Path $root "eboot\EBOOT.elf"
    if (-not [IO.File]::Exists($elf)) { Stop-Start "The game's own program is missing: $elf", "$again." -Code 80 }
    if ((Get-FileSha $elf) -ne $Title.eboot_elf_sha256) {
        Stop-Start "$elf is not the one of $($Title.name), $($Title.edition) ($($Title.title_id)).", "The game was built for that copy. $again." -Code 72
    }
    $disc = Join-Path $root "game\disc"
    if (-not [IO.File]::Exists((Join-Path $disc "PS3_GAME\PARAM.SFO"))) {
        if (Test-Junction $disc) {
            Stop-Start "Your game folder is not where it was: $(@((Get-Item -LiteralPath $disc -Force).Target)[0])", "Put it back there. Or: $again and choose the folder again." -Code 80
        }
        Stop-Start "The game's files are missing: there is no PS3_GAME folder in $disc", "$again." -Code 80
    }
    $why = Test-Archives (Join-Path $disc "PS3_GAME") $Title
    if ($why) { Stop-Start $why, "$again." -Code 80 }
    $elf
}

# The system software's files, if there are any: game\dev_flash, else those of an RPCS3 that config.local.json names. The game
# starts without them: its program names nothing in /dev_flash, and the modules it needs are translated into it.
function Get-DevFlash($Config) {
    foreach ($f in @(Join-Path $root "game\dev_flash") + @(Get-Rpcs3Folders ([string]$Config.rpcs3) "dev_flash")) {
        if ($f -and [IO.Directory]::Exists((Join-Path $f "sys\external"))) { return $f }
    }
    ""
}

# Saves: from -ImportSaves, from import-saves\, and once, while there are none yet, from RPCS3
function Add-Saves($Title, $Config, [string]$SaveDir, [string]$Data) {
    $facts = $Title.saves
    $backups = Join-Path $Data "saves-backup"
    $asked = Join-Path $Data "asked-for-saves.txt"
    $known = Join-Path $Data "imported-saves.txt"
    $drop = Join-Path $root "import-saves"
    $once = @(if ([IO.File]::Exists($known)) { [IO.File]::ReadAllLines($known) })

    if ($ImportSaves) {
        if (-not [IO.Directory]::Exists($ImportSaves)) { Stop-Start "There is no folder $ImportSaves" }
        $found = @(Find-Saves $ImportSaves $facts)
        foreach ($s in $found | Where-Object Problem) { Say "Not copied: $($s.Path): $($s.Problem)." }
        $good = @(Select-NewestSaves ($found | Where-Object { -not $_.Problem }))
        if (-not $good.Count) { Stop-Start "No save of $($Title.name) ($($Title.title_id)) that can be used in $ImportSaves", "A save is a folder named $($facts.prefix)0, $($facts.prefix)1 and so on." }
        Say "Saves copied in: $(Import-Saves $good $SaveDir $backups $facts) of $($good.Count) (the others were there already)."
    }
    if (-not [IO.Directory]::Exists($drop)) {
        try {
            [void][IO.Directory]::CreateDirectory($drop)
            [IO.File]::WriteAllLines((Join-Path $drop "README.txt"), [string[]]@(
                "Saves from RPCS3 or a PS3 go here: the whole folder of each save, named $($facts.prefix)0, $($facts.prefix)1 and so on.",
                "At the next start of the game they are copied to your saves, each one once. What is here stays as it is.",
                "A save that a copy replaces is kept in $backups",
                "",
                "RPCS3 has them in dev_hdd0\home\00000001\savedata.",
                "A PS3 encrypts its saves: they must be decrypted with a save tool for the PS3 before the PC version can read them."))
        } catch { Write-Log "import-saves could not be made: $($_.Exception.Message)" }
    }
    $there = @(Find-Saves $drop $facts)
    # "once" holds as long as the save lies there: taken out and put back later, it is meant
    $still = @($once | Where-Object { @($there | ForEach-Object { "$($_.Sha) $($_.Name)" }) -contains $_ })
    if ($still.Count -lt $once.Count) { $once = $still; [IO.File]::WriteAllLines($known, [string[]]$once) }
    $new = @($there | Where-Object { $_.Problem -or $once -notcontains "$($_.Sha) $($_.Name)" })
    foreach ($s in $new | Where-Object Problem) { Say "Not copied: $($s.Path): $($s.Problem)." }
    $good = @(Select-NewestSaves ($new | Where-Object { -not $_.Problem }))
    if ($good.Count) {
        Say "Saves copied in from ${drop}: $(Import-Saves $good $SaveDir $backups $facts)"
        [IO.File]::AppendAllLines($known, [string[]]@($good | ForEach-Object { "$($_.Sha) $($_.Name)" }))
    }

    $mine = @(Find-Saves $SaveDir $facts)
    foreach ($s in $mine | Where-Object Problem) {
        Say "Your save $($s.Name) cannot be used: $($s.Problem)."
        $b = Find-BackupOf $s.Name $backups $facts
        if ($b -and (Read-YesNo "Put the copy from $($b.When.ToString('yyyy-MM-dd HH:mm')) in its place? The other one goes to $backups." $Answer)) {
            [void](Import-Saves @($b) $SaveDir $backups $facts)
            Say "The copy is in its place."
        }
    }
    if ($mine.Count) { return }
    if (-not [IO.File]::Exists($asked)) {
        $from = @(Get-Rpcs3SaveFolders ([string]$Config.rpcs3))
        $good = @(Select-NewestSaves ($from | ForEach-Object { Find-Saves $_ $facts } | Where-Object { -not $_.Problem }))
        if ($good.Count) {
            $last = $good | Sort-Object When | Select-Object -Last 1
            Say "RPCS3 has $($good.Count) save(s) of the game, the newest from $($last.When.ToString('yyyy-MM-dd HH:mm')): $(Split-Path -Parent $last.Path)"
            $yes = Read-YesNo "Copy them for the PC version? They stay in RPCS3 as they are." $Answer
            if ($null -ne $yes) { [IO.File]::WriteAllText($asked, "$(Get-Date -Format s) $(if ($yes) { 'yes' } else { 'no' })`r`n") }
            if ($yes) { Say "Saves copied in: $(Import-Saves $good $SaveDir $backups $facts)"; return }
        }
    }
    Say "There is no save yet: the game starts from the beginning."
    Say "To go on with a save from RPCS3 or a PS3, put its folder ($($facts.prefix)0 ...) into $drop and start again."
}

# On a PC that also tests the port: the tests' own lock ("lock" in config.local.json), so that none starts while somebody
# plays. The player goes before the tests that wait.
function Enter-TestLock($Config) {
    if (-not $Config.lock -or -not [IO.File]::Exists($Config.lock)) { return $null }
    $dir = Join-Path (Split-Path -Parent (Split-Path -Parent $Config.lock)) "work"
    if (-not [IO.Directory]::Exists($dir)) { return $null }
    $queue = Join-Path $dir "game.lock.queue"; $owner = Join-Path $dir "game.lock.owner"
    [void][IO.Directory]::CreateDirectory($queue)
    $r = @{ File = $null; Ticket = Join-Path $queue "00000000000000000_$PID.t" }
    [IO.File]::WriteAllText($r.Ticket, "player (start_game.ps1)")
    $said = $false
    while ($true) {
        try { $r.File = [IO.File]::Open((Join-Path $dir "game.lock"), "OpenOrCreate", "ReadWrite", "None"); break } catch [IO.IOException] {}
        if ($NoWait) { break }
        if (-not $said) {
            Say "A test is running on this PC ($(try { [IO.File]::ReadAllText($owner).Trim() } catch { '?' })). The game starts when it has ended."
            Say "Press Enter to start at once."
            $said = $true
        }
        for ($i = 0; $i -lt 20; $i++) {
            Start-Sleep -Milliseconds 100
            try { if ([Console]::KeyAvailable -and [Console]::ReadKey($true).Key -eq "Enter") { return $r } } catch {}
        }
    }
    if ($r.File) { try { [IO.File]::WriteAllText($owner, "Player's game running since $(Get-Date -Format HH:mm:ss)") } catch {} }
    $r
}
# The menu asked for the update when it quit: in the port's own window, else in one with nothing but text. This one here ends at once: Windows reads
# a .cmd line by line, and "Play inFAMOUS.cmd" may be another one afterwards
function Start-Update {
    Say "The update starts in a window of its own."
    $psi = New-Object System.Diagnostics.ProcessStartInfo (Join-Path $root "inFAMOUS.exe"), "--update"
    $psi.WorkingDirectory = $root
    if ([IO.File]::Exists($psi.FileName)) { try { [void][System.Diagnostics.Process]::Start($psi); return } catch { Write-Log "inFAMOUS.exe: $($_.Exception.GetBaseException().Message)" } }
    $psi.FileName = Join-Path $PSHOME "powershell.exe"
    $psi.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$(Join-Path $PSScriptRoot "update_port.ps1")`" -Console"
    [void][System.Diagnostics.Process]::Start($psi)
}
function Exit-TestLock($Lock) {
    if (-not $Lock) { return }
    if ($Lock.File) { $Lock.File.Close() }
    try { [IO.File]::Delete($Lock.Ticket) } catch {}
}

# The program once without a window, a sound or the game: it makes what the title screen would make, with every processor, and
# says how far it is ("SHADERS <done> <total>", or a sentence for the player when it cannot). Its log goes to logs\shaders.log.
# Broken off, the next one or the title screen goes on from there. Returns the program's exit code; 0 = all of them are there.
function Invoke-Preparation($Start, [string]$LogFile) {
    $Start.FileName = $Start.EnvironmentVariables["INF1_EXE"]
    $Start.Arguments = "--prepare-shaders `"$($Start.EnvironmentVariables["INF1_ELF"])`""
    $Start.CreateNoWindow = $true
    $Start.RedirectStandardOutput = $true; $Start.RedirectStandardError = $true
    $quiet = 300                                        # seconds without a word: something hangs, in the driver most likely
    $file = New-Object IO.FileStream($LogFile, "Create", "Write", "Read")
    $t0 = Get-Date
    $p = [System.Diagnostics.Process]::Start($Start)
    try {
        $copy = $p.StandardError.BaseStream.CopyToAsync($file)
        while ($true) {
            $next = $p.StandardOutput.ReadLineAsync()
            if (-not $next.Wait($quiet * 1000)) { Say "The shaders: nothing happened for $([int]($quiet / 60)) minutes, given up. The game makes them at its title screen."; return -1 }
            $line = $next.Result
            if ($null -eq $line) { break }
            if ($line -match '^SHADERS (\d+) (\d+)$') { Show-Progress "Preparing the shaders for this graphics card: $($Matches[1]) of $($Matches[2])" }
            elseif ($line) { Say $line }
        }
        $p.WaitForExit(); [void]$copy.Wait(5000)
        Write-Log ("shaders: {0:N0} s, ended with {1}" -f ((Get-Date) - $t0).TotalSeconds, $p.ExitCode)
        if ($p.ExitCode -eq 0) { Say ("The shaders for this graphics card are ready ({0:N0} s)." -f ((Get-Date) - $t0).TotalSeconds) }
        elseif ($p.ExitCode -lt 0) { Say ("The shaders could not be prepared (0x{0:X8}). The game makes them at its title screen." -f $p.ExitCode) }
        $p.ExitCode
    } finally {
        if (-not $p.HasExited) { try { $p.Kill() } catch {} }
        $file.Close()
    }
}

$status = 0; $lock = $null
try {
    $data = if ($env:RECOMPLAUNCHER_DATA) { $env:RECOMPLAUNCHER_DATA } else { Join-Path $root "recompdata" }
    if ($env:RECOMPLAUNCHER_DATA -or [IO.Directory]::Exists($data)) { $cache = $data }
    else {
        if (-not $env:APPDATA -or -not $env:LOCALAPPDATA) { Stop-Start "Windows does not say where this user's files are (APPDATA, LOCALAPPDATA)." }
        $data = Join-Path $env:APPDATA "inFAMOUS-port"; $cache = Join-Path $env:LOCALAPPDATA "inFAMOUS-port"
    }
    $logs = Join-Path $data "logs"; $saveDir = Join-Path $data "gamedata\dev_hdd0\home\00000001\savedata"
    foreach ($d in $logs, $saveDir, (Join-Path $cache "shader_cache")) { [void][IO.Directory]::CreateDirectory($d) }

    # the game holds its log as long as it runs, also when this window was closed
    $gameLog = Join-Path $logs "game.log"
    if ([IO.File]::Exists($gameLog)) {
        try { [IO.File]::Open($gameLog, "Open", "ReadWrite", "None").Close() }
        catch [IO.IOException] { Stop-Start "The game is running already. (Or another program holds $gameLog open.)" -Code 69 }
    }
    $script:log = New-Object IO.StreamWriter((Join-Path $logs "start.log"), $false, (New-Object Text.UTF8Encoding $false))
    $script:log.AutoFlush = $true
    Write-Log "$(Get-Date -Format s) $root, Windows $([Environment]::OSVersion.Version), PowerShell $($PSVersionTable.PSVersion), $([Environment]::ProcessorCount) processors"

    $title = Get-Title $root
    $config = New-Object PSObject
    $cfgFile = Join-Path $root "config.local.json"
    if ([IO.File]::Exists($cfgFile)) {
        try { $config = [IO.File]::ReadAllText($cfgFile) | ConvertFrom-Json } catch { Say "This file is not valid JSON, so nothing in it counts: $cfgFile ($($_.Exception.Message.Split("`r`n")[0]))" }      # (the game needs none of it)
    }
    [void](Test-GameFiles $title)
    $exe = Get-Item -LiteralPath (Join-Path $root "work\port\build\InfamousRecomp.exe")
    Write-Log "$($exe.Name) $($exe.Length) bytes, $($exe.LastWriteTime.ToString('s'))"

    # On a PS3 the system makes this folder before the game installs its files into it. ne.bv is what the game writes last.
    $usr = Join-Path $root "game\dev_hdd0\game\$($title.title_id)\USRDIR"
    [void][IO.Directory]::CreateDirectory($usr)
    if (-not $PrepareShaders) {
        # The game reads its files where they are (engine/runtime/ppu/ppu_fs_install.h). Only a linked game on another drive is copied, as on a PS3.
        $copies = $false; $disc = Join-Path $root "game\disc"
        if (-not [IO.File]::Exists((Join-Path $usr "ne.bv")) -and (Test-Junction $disc)) {
            $at = [string]@((Get-Item -LiteralPath $disc -Force).Target)[0]
            $copies = $at -and [IO.Path]::GetPathRoot($at) -ne [IO.Path]::GetPathRoot($usr)
        }
        if ($copies) {
            Say "The game has not installed its files yet: this first start copies about 1.2 GB inside the port's folder, as on a PS3."
            Say "Leave it running until then; when it is closed before, the next start copies again."
        }
        $free = [long]::MaxValue; try { $free = (New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($usr))).AvailableFreeSpace } catch {}      # (no drive letter: not known)
        $least = if ($copies) { 1.5 } else { 0.2 }          # (the copy asks for 1,390,592 KB; otherwise only saves, logs and shaders are written)
        if ($free -lt $least * 1GB) {
            Say "There is less than $least GB free on $([IO.Path]::GetPathRoot($usr)): $(if ($copies) { 'the game may refuse to start' } else { 'saving may fail' }). Make room first."
        }
        # what goes wrong with copies does not keep anybody from playing: the saves themselves are not touched by it
        try { Add-Saves $title $config $saveDir $data }
        catch [System.OperationCanceledException] { throw }
        catch {
            if ($ImportSaves) { throw }
            Say "The start could not look through the saves or copy one in: $($_.Exception.Message)"
        }
        try {
            $kept = Backup-Saves $saveDir (Join-Path $data "saves-backup")
            if ($kept) { Write-Log "saves copied to $kept" }
        } catch { Say "No new backup of your saves this time: $($_.Exception.Message)" }
    }

    try { $g = Get-GamePath $root; $d = Get-GamePath $data; $c = Get-GamePath $cache }
    catch { Stop-Start "$($_.Exception.Message)", "Move the port to a folder with a plain name, for example C:\Games\inFAMOUS" }
    $flash = Get-DevFlash $config
    if ($flash) { try { $flash = Get-GamePath $flash } catch { $flash = "" } }

    $vars = @{
        PS3_VFS_ROOT                = "$g\game\disc"
        PS3_HDD0_ROOT               = "$g\game\dev_hdd0"
        PS3_DEV_FLASH               = $flash                   # empty: the game looks in game\dev_flash
        PS3_GAMEDATA_ROOT           = "$d\gamedata"
        PS3_OVERLAY_INI             = "$d\settings.ini"
        PS3_INPUT_MAP               = "$d\input.toml"
        PS3RECOMP_VK_SHADER_CACHE   = "$c\shader_cache"
        PS3_ARABIC_DIR              = "$c\arabic"              # (its default is the folder of the inFAMOUS 2 port)
        PS3_TITLE                   = "inFAMOUS"
        PS3RECOMP_VK_WINDOW         = "1"
        PS3RECOMP_VK_GUEST_PROGRAMS = "1"
        PS3_VERBOSE                 = "0"                      # the log goes to a file: without this the game writes a line per wait
        PS3_LAUNCHER_RESTART        = "1"                      # the menu's "restart": the game ends with $restart and is started again here
        PS3_LAUNCHER_PID            = "$PID"                   # ... while this script is there: the game goes on when its window is closed
        PS3_LOG_MAX_MB              = "32"                     # game.log and game-out.log: their start and their newest part, never more
    }
    if ($Fullscreen -or $env:RECOMPLAUNCHER_MODE -eq "bigpicture") { $vars.PS3RECOMP_VK_FULLSCREEN = "1" }

    # Newer versions: tools\update_check.ps1 looks for them beside the game, F2 > Updates shows them. In RecompLauncher's folder and in a checkout
    # somebody else sees to that
    $by = "none"; $lib = Join-Path $PSScriptRoot "update_lib.ps1"
    if (-not $PrepareShaders -and [IO.File]::Exists($lib)) { . $lib; $by = Get-UpdatesBy $root }
    if ($by) { $vars.PS3_UPDATE_BY = $by }
    else {
        [void][IO.Directory]::CreateDirectory((Join-Path $root "work\update"))
        foreach ($f in "status.txt", "check-now") { try { [IO.File]::Delete((Join-Path $root "work\update\$f")) } catch {} }        # of the last time
        $vars.PS3_UPDATE_DIR = "$g\work\update"; $vars.PS3_LAUNCHER_UPDATE = "1"
    }

    # cmd only for its ">": the game then writes into the files itself and does not need this window. All paths go in as
    # variables between double quotes (safe_paths.ps1).
    $psi = New-Object System.Diagnostics.ProcessStartInfo (Join-Path $env:SystemRoot "System32\cmd.exe")
    $psi.Arguments = '/d /v:off /s /c ""%INF1_EXE%" "%INF1_ELF%" >"%INF1_OUT%" 2>"%INF1_LOG%""'
    $psi.WorkingDirectory = $d
    $psi.UseShellExecute = $false
    if (-not $KeepEnvironment) {
        $drop = @($psi.EnvironmentVariables.Keys | Where-Object { $_ -match '^(PS3_|PS3RECOMP_|PAD_|GCM_|RSX_|SPU_|SPURS_|PPU_|LLVM_PROFILE_)' })
        foreach ($k in $drop) { $psi.EnvironmentVariables.Remove($k) }
        if ($drop.Count) { Write-Log "variables left out: $($drop -join ', ')" }
    }
    foreach ($k in $vars.Keys) { if ($vars[$k]) { $psi.EnvironmentVariables[$k] = $vars[$k]; Write-Log "$k=$($vars[$k])" } }
    $psi.EnvironmentVariables["INF1_EXE"] = "$g\work\port\build\InfamousRecomp.exe"
    $psi.EnvironmentVariables["INF1_ELF"] = "$g\eboot\EBOOT.elf"
    $psi.EnvironmentVariables["INF1_OUT"] = "$d\logs\game-out.log"
    $psi.EnvironmentVariables["INF1_LOG"] = "$d\logs\game.log"

    if (Get-Process DS4Windows -ErrorAction SilentlyContinue) {
        Say "DS4Windows is running: the game may see two controllers. Close it if one press counts twice."
    }
    $lock = Enter-TestLock $config
    if ($PrepareShaders) { exit (Invoke-Preparation $psi (Join-Path $logs "shaders.log")) }
    Say "Starting inFAMOUS. F2 opens the PC settings, F1 the frame counter, Alt+Enter is fullscreen."
    Say "This window may be closed: the game goes on without it."
    if (-not $by) {
        $ini = Join-Path $data "settings.ini"; $quiet = [IO.File]::Exists($ini) -and [IO.File]::ReadAllText($ini) -match '(?m)^\s*PS3_UPDATE_CHECK\s*=\s*0\s*$'
        $watch = [PowerShell]::Create()         # a thread of this process: the game does not wait for it, and it ends with this window
        [void]$watch.AddScript('param($Check, $Root, $Quiet) & $Check -Root $Root -Watch -NoAsk:$Quiet').AddArgument((Join-Path $PSScriptRoot "update_check.ps1")).AddArgument($root).AddArgument([bool]$quiet)
        [void]$watch.BeginInvoke()
    }
    $runs = 0
    do {
        if ([IO.File]::Exists($gameLog)) { [IO.File]::Copy($gameLog, (Join-Path $logs "game-before.log"), $true) }
        $t0 = Get-Date
        $p = [System.Diagnostics.Process]::Start($psi)
        $p.WaitForExit()
        $code = $p.ExitCode
        Write-Log ("ended after {0:N0} s with 0x{1:X8}" -f ((Get-Date) - $t0).TotalSeconds, $code)
        $runs++
        if ($code -eq $restart) { Say "The game asked for a new start." }
    } while ($code -eq $restart -and $runs -lt 50)

    if ($code -eq $update -and -not $by) { Start-Update; exit 0 }
    # below 0 = Windows ended it (0xC0000005 and the like); 2 to 5 are the engine's own, it has said why in a window. Without the
    # engine's first words Windows never let it start: cmd then has written Windows' reason into the log and says 1
    if ($code -eq 0xC0000135) { Stop-Start "A file that the game needs to start is missing or was taken away (0xC0000135).", "Run Setup.cmd in $root again. When it happens again, look at what your antivirus program has put away." -Code 83 }
    if ($code -lt 0) { Stop-Start ("The game stopped with an error (0x{0:X8})." -f $code), "What it wrote is in $logs" -Code 81 }
    if ($code -ge 2 -and $code -le 5) { Stop-Start "The game could not start (status $code). The reason is at the end of $gameLog" -Code $(if ($code -eq 4) { 77 } else { 82 }) }
    if ($code -and ((Get-Date) - $t0).TotalSeconds -lt 60) {
        $said = @(try { [IO.File]::ReadAllLines($gameLog) | Where-Object { $_.Trim() } | Select-Object -Last 1 } catch {})
        $ran = try { [IO.File]::ReadAllText((Join-Path $logs "game-out.log")).Contains("game runner") } catch { $true }
        if (-not $ran) {
            Stop-Start "Windows did not start the game: $said", "An antivirus program, Smart App Control or a rule of this PC's administrator may hold it back, because it was made on this PC.",
                       "Look there for $($exe.Name) and allow it, if that is yours to decide." -Code 83
        }
        Stop-Start "The game could not start (status $code): $said", "What it wrote is in $logs"
    }
} catch [System.OperationCanceledException] {
    Say ""; Say $_.Exception.Message
    $status = 1
} catch {
    Say ""; Say "$(if ($PrepareShaders) { "The shaders could not be prepared, the game makes them at its title screen" } else { "The start failed" }): $($_.Exception.Message)"
    if ($script:log) { Say "Details: $(Join-Path $logs 'start.log')" }
    Write-Log ($_.InvocationInfo.PositionMessage + "`r`n" + $_.ScriptStackTrace)
    $status = 1
} finally {
    Exit-TestLock $lock
    if ($script:log) { $script:log.Close() }
}
# (never 1 for the launcher: that is what PowerShell itself says when it may not run a script)
if ($status -and ($env:RECOMPLAUNCHER -eq "1" -or $env:PORT_WINDOW -eq "1")) { $status = if ($global:PortStop) { $global:PortStop } else { 82 } }
exit $status
