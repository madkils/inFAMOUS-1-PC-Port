# Plays from a save for a while: run, jump, look around, aim and shoot, in a loop that starts at the world's first frame.
#   tools\with_lock.ps1 -Who <name> -Cmd "& 'S:\...\tools\play.ps1' -Saves work\saves\02,work\saves\29"
# Each -Saves entry is a folder with one save in it (the game loads the newest by itself). One report line per save: what
# run.ps1 says, faults, frames per 10 s, and how often SPU code had to be interpreted.
# -Stand touches nothing: the save's first view stays, so two runs draw the same thing. Use it to compare speeds; the
# scripted run goes by the clock and ends up somewhere else when the frame rate changes.
param(
    [Parameter(Mandatory = $true)][string[]]$Saves,
    [int]$Seconds = 110,
    [string]$Tag = "play",
    [switch]$Stand,
    [switch]$NoShots,            # no pictures: taking one can hold the game up for a frame
    [int[]]$ShotsAt = @(),       # pictures at these seconds instead of 14 over the run
    [switch]$FromWorld,          # -Seconds and -ShotsAt count from the world's first frame, as the inputs' w-times do
    [double]$LoopFrom = 5,       # the loop begins so many seconds after the world's first frame
    [string]$More = "",          # more inputs for the script, for example w100:0x0008 (START 100 s into the world)
    [hashtable]$Env = @{},
    [string]$Exe = ""            # another engine than the one in work\port\build
)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
# second, buttons, hold: 0x10000 up/0x20000 down/0x40000 left/0x80000 right = left stick, 0x400000/0x800000 = look
$loop = @("0:0x10000:6", "2:0x4000", "4:0x4000", "6.5:0x800000:1", "8:0x0400:3.5", "8.8:0x0800", "9.6:0x0800", "10.4:0x0800",
          "12:0x50000:5", "14:0x4000", "17.5:0x8000", "18.3:0x8000", "19.5:0x400000:0.7", "20.5:0x10000:7", "23:0x4000", "28:0x2000")
$script = foreach ($n in 0..[math]::Min(35, [math]::Floor($Seconds / 30))) { foreach ($e in $loop) { $f = $e.Split(":", 2); "w{0}:{1}" -f ([double]$f[0] + $LoopFrom + 30 * $n), $f[1] } }
foreach ($s in $Saves) {
    $from = if ([System.IO.Path]::IsPathRooted($s)) { $s } else { "$root\$s" }
    $t = "{0}_{1}" -f $Tag, (Split-Path -Leaf $from)
    $mark = "$root\work\runs\$t\world.mark"
    # (save 02 stops at a tutorial screen after about 85 s: START, then circle out of the menu behind it)
    $past = if ((Split-Path -Leaf $from) -eq "02") { "w85:0x0008,w88:0x2000,w89.5:0x2000,w91:0x2000" }
    $vars = @{ PAD_SCRIPT = ((@($script) + @($past, $More | Where-Object { $_ })) -join ","); PAD_SCRIPT_WAIT = $mark; PS3RECOMP_ENG_WORLD_MARK = $mark; PS3_HANG_DUMP = "1" }
    if ($Stand) { $vars.Remove("PAD_SCRIPT") }
    foreach ($k in $Env.Keys) { $vars[$k] = $Env[$k] }
    $every = [math]::Max(10, [math]::Floor($Seconds / 14))
    $shots = if ($ShotsAt) { $ShotsAt } elseif ($NoShots) { @() } else { @(28..$Seconds | Where-Object { ($_ - 28) % $every -eq 0 }) }
    $line = & "$PSScriptRoot\run.ps1" -Tag $t -Seconds $Seconds -ShotsAt $shots -SaveFrom $from -Env $vars -Exe $Exe -ShotsFrom $(if ($FromWorld) { $mark } else { '' }) | Select-Object -Last 1
    $log = "$root\work\runs\$t\stderr.log"
    $faults = @(Select-String -Path $log -Pattern "-> status=\d+.* FAULT|\[spu-depth\]|ACCESS_VIOLATION|\[jobs\] (LEFT OUT|FATAL)|\[ppu\] (still|FATAL):" -CaseSensitive).Count
    $interp = @(Select-String -Path $log -Pattern "branched into unlifted" -SimpleMatch).Count
    $frames = @(Select-String -Path $log -Pattern "C4 10 s: (\d+) frames" | ForEach-Object { $_.Matches[0].Groups[1].Value }) -join " "
    "$line"
    "    save $(Split-Path -Leaf $from): faults $faults, interpreted SPU branches logged $interp, frames per 10 s: $frames"
    $py = try { (Get-Content "$root\config.local.json" -Raw | ConvertFrom-Json).python } catch {}       # tools\fault_checks.py: said only when it finds one
    if ($py) { & $py -P "$PSScriptRoot\fault_checks.py" log "$root\work\runs\$t" | Select-String "^FAULT" -CaseSensitive | ForEach-Object { "    $($_.Line)" }; $global:LASTEXITCODE = 0 }
}
