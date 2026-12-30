# One test run of the port: start, screenshots at given times, end, short report.
#   tools\with_lock.ps1 -Who <name> -Cmd "& 'S:\...\tools\run.ps1' -Tag boot01 -Seconds 60"
# Everything of a run lives in work\runs\<tag>: log, pictures, its own saves and settings. The player's saves, settings
# and shader cache are never read or written.
param(
    [Parameter(Mandatory = $true)][string]$Tag,
    [int]$Seconds = 60,
    [int[]]$ShotsAt = @(10, 25, 40, 55),
    [string]$SaveFrom = "",          # a folder of saves (as in saves-backup) to start with
    [hashtable]$Env = @{},
    [string]$Exe = "",
    [string]$Until = "",             # a text of the log: the run ends -UntilAfter seconds after it appears
    [int]$UntilAfter = 6,
    [string]$ShotsFrom = ""          # a file: -ShotsAt and -Seconds count from the moment it is there (90 s at most), not from the start
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = "$root\work\port\build\InfamousRecomp.exe" }
$out = "$root\work\runs\$Tag"
if (Test-Path $out) { Remove-Item -Recurse -Force $out }
$savedata = "$out\gamedata\dev_hdd0\home\00000001\savedata"
New-Item -ItemType Directory -Force $savedata, "$out\appdata" , "$root\work\localappdata" | Out-Null
if ($SaveFrom) { Copy-Item "$SaveFrom\*" $savedata -Recurse -Force }
$rpcs3 = (Get-Content "$root\config.local.json" -Raw | ConvertFrom-Json).rpcs3

$vars = @{
    PS3_VFS_ROOT                = "$root\game\disc"
    PS3_HDD0_ROOT               = "$root\game\dev_hdd0"
    PS3_GAMEDATA_ROOT           = "$out\gamedata"
    PS3_DEV_FLASH               = "$rpcs3\dev_flash"
    PS3_TITLE                   = "inFAMOUS"
    PS3_LANG                    = "en"
    PS3_AUDIO_VOLUME            = "15"
    PS3_PAD_SDL                 = "0"     # a real controller must not steer a test
    PS3_VERBOSE                 = "0"
    PS3_NO_MSGBOX               = "1"
    PS3RECOMP_VK_WINDOW         = "1"
    SDL_WINDOW_ACTIVATE_WHEN_SHOWN = "0"  # the window must not take the keyboard from whoever works here (F2 opened the menu in a test)
    PS3RECOMP_VK_GUEST_PROGRAMS = "1"
    PS3_QUALITY_FIRST           = "0"     # the same picture on every PC, not what the first start picks for this one
    PS3RECOMP_ASPECT            = "16:9"  # whatever screen this PC has; a wide test gives "auto" and PS3RECOMP_VK_WINDOW_SIZE
    PS3RECOMP_KEEP_AWAKE        = "0"
    PS3_OVERLAY_INI             = "$out\settings.ini"
    PS3_OVERLAY_HUD             = "0"
    PS3RECOMP_FPS_CAP           = "0"     # no frame limit: tests measure the free rate (without this line it is 60)
    PS3_MOVIE_SKIP_AUTO         = "splash" # the film with the logos, 10 s in which nothing is loaded ("" = play it)
    APPDATA                     = "$out\appdata"
    LOCALAPPDATA                = "$root\work\localappdata"   # the shader cache of the tests, kept between runs
}
$ask = "$out\shot.req"              # pictures come from the game itself: one of the window is black while the display sleeps
Remove-Item $ask, "$ask.ready" -ErrorAction SilentlyContinue
$vars.PS3RECOMP_SHOT_REQ = $ask
foreach ($k in $Env.Keys) { $vars[$k] = [string]$Env[$k] }
$ask = $vars.PS3RECOMP_SHOT_REQ

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = $Exe
$psi.Arguments = "`"$root\eboot\EBOOT.elf`""
$psi.WorkingDirectory = $out
$psi.UseShellExecute = $false
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
foreach ($k in $vars.Keys) { $psi.EnvironmentVariables[$k] = $vars[$k] }

$t0 = Get-Date
$p = [System.Diagnostics.Process]::Start($psi)
try {                         # whatever breaks here: the game must not be left running
# both streams straight to disk while the game runs: a full pipe would stop it. Buffer size 1 = written at once: with the
# usual 4 KB a line of the log, and with it -Until and the timeline, came up to 10 s late.
$fo = New-Object System.IO.FileStream("$out\stdout.log", "Create", "Write", "ReadWrite", 1)
$fe = New-Object System.IO.FileStream("$out\stderr.log", "Create", "Write", "ReadWrite", 1)
$co = $p.StandardOutput.BaseStream.CopyToAsync($fo, 4096); $ce = $p.StandardError.BaseStream.CopyToAsync($fe, 4096)
$cpu = 0.0; $mem = 0; $own = [long]0     # own: what Windows has to promise the game, in use or not
# Waits until that second of the run. $true when there is nothing left to wait for: the game ended by itself, or it stands
# still (the engine's "ref stuck" line: no frame for 2 s) and has had 6 s to write its reports, or -Until was reached.
# timeline.txt: how many lines the log had at each half second, to find out when a line was written.
$stalled = $null; $reached = $null; $seen = 0L; $rest = ""; $lines = 0
function Wait-Run([double]$second) {
    while ((Get-Date) -lt $t0.AddSeconds($second)) {
        if ($p.WaitForExit(500)) { return $true }
        if ($script:reached -and ((Get-Date) - $script:reached).TotalSeconds -ge $UntilAfter) { return $true }
        if (-not $script:stalled) {
            $r = New-Object System.IO.FileStream("$out\stderr.log", "Open", "Read", "ReadWrite")
            try {
                [void]$r.Seek($script:seen, "Begin")
                $new = (New-Object System.IO.StreamReader($r)).ReadToEnd()
                $script:lines += $new.Split("`n").Count - 1
                $text = $script:rest + $new
                $script:seen = $r.Length
            } finally { $r.Dispose() }
            [System.IO.File]::AppendAllText("$out\timeline.txt", ("{0:N1} {1}`n" -f ((Get-Date) - $t0).TotalSeconds, $script:lines))
            if ($text.Contains("ref stuck at")) { $script:stalled = Get-Date }
            if ($Until -and -not $script:reached -and $text.Contains($Until)) { $script:reached = Get-Date }
            $script:rest = $text.Substring([Math]::Max(0, $text.Length - 80))
        } elseif (((Get-Date) - $script:stalled).TotalSeconds -gt 6) { return $true }
    }
    return $false
}
$first = 0.0
while ($ShotsFrom -and -not (Test-Path $ShotsFrom) -and $first -lt 90) { $first = ((Get-Date) - $t0).TotalSeconds + 0.5; if (Wait-Run $first) { break } }
foreach ($ts in ($ShotsAt | Where-Object { $_ -lt $Seconds } | Sort-Object)) {
    if (Wait-Run ($first + $ts)) { break }
    try { & "$PSScriptRoot\window_shot.ps1" -ProcessId $p.Id -ReqFile $ask -Out "$out\shot_${ts}s.png" } catch { "shot at ${ts} s: $($_.Exception.Message)" }
    try { $p.Refresh(); $cpu = $p.TotalProcessorTime.TotalSeconds; $mem = $p.WorkingSet64; $own = [Math]::Max($own, [long]$p.PrivateMemorySize64) } catch {}
}
if (-not $p.HasExited) { [void](Wait-Run ($first + $Seconds)) }
$alone = $p.HasExited
if (($stalled -or $reached) -and -not $alone) {
    try { & "$PSScriptRoot\window_shot.ps1" -ProcessId $p.Id -ReqFile $ask -Out "$out\shot_end.png" } catch { "shot of the end: $($_.Exception.Message)" }
}
$ran = ((Get-Date) - $t0).TotalSeconds
if (-not $alone) {
    try { $p.Refresh(); $cpu = $p.TotalProcessorTime.TotalSeconds; $mem = $p.WorkingSet64; $own = [Math]::Max($own, [long]$p.PrivateMemorySize64) } catch {}
    $shut = [Diagnostics.Stopwatch]::StartNew()
    [void]$p.CloseMainWindow()
    if (-not $p.WaitForExit(15000)) {
        "run ${Tag}: did not close within 15 s, ended by force"
        try { $p.Kill() } catch { }   # it may be ending by itself at this very moment: Kill then says "access is denied"
        $p.WaitForExit()
    }
    $shut = ", closed in {0:N1} s" -f $shut.Elapsed.TotalSeconds
}
[void]$co.Wait(5000); [void]$ce.Wait(5000); $fo.Close(); $fe.Close()
$code = "0x{0:X8}" -f $p.ExitCode
"run ${Tag}: {0:N0} s, {1}, cpu {2:N0} s, memory {3:N0} MB, log {4:N0} KB, own memory {5:N0} MB{6}" -f $ran, $(if ($alone) { "ENDED BY ITSELF with $code" } elseif ($stalled) { "STOOD STILL after {0:N0} s" -f ($stalled - $t0).TotalSeconds } elseif ($reached) { "REACHED it after {0:N1} s" -f ($reached - $t0).TotalSeconds } else { "stopped by the test" }), $cpu, ($mem / 1MB), ((Get-Item "$out\stderr.log").Length / 1KB), ($own / 1MB), $shut
} finally {
    if (-not $p.HasExited) { try { $p.Kill() } catch { }; "run ${Tag}: BROKE OFF, the game was ended" }
}
