# RecompLauncher's setup step on Windows ("RecompLauncher.cmd --prepare", recomplauncher.json): tools\setup.ps1 without its window and
# without questions.
#   --game=<folder or .iso>   the player's copy; without it the one that this folder keeps (game\disc)
#   --disc-key=<file>         the key of an encrypted disc image, or the license (.rap) of a copy from the PlayStation Store
#   --own-folders             for the port's own window (inFAMOUS.exe): the player's files stay in %APPDATA%\inFAMOUS-port, no recompdata, and
#                             a game that is built already is looked through again
#   --link-game               a game in a folder stays where it is: game\disc becomes a link to it (setup.ps1 -LinkGame)
# On its output: "progress <0..1> <text>", "wrong-input <id> <reason>" (the ids of recomplauncher.json's inputs), and Setup's own lines. The
# whole log is work\logs\setup.log. It ends with 0 or one of recomplauncher.json's "exit_codes"; never with 1, that is PowerShell itself.
$ErrorActionPreference = "Stop"
if ($ExecutionContext.SessionState.LanguageMode -ne "FullLanguage") {
    Write-Host "The administrator of this PC lets no script work here (AppLocker or App Control). The port can only be used on this PC when they allow it."
    exit 83
}
$root = Split-Path -Parent $PSScriptRoot
$utf8 = New-Object Text.UTF8Encoding $false
$lineOut = New-Object IO.StreamWriter ([Console]::OpenStandardOutput(), $utf8); $lineOut.AutoFlush = $true
$stamp = Join-Path $root "work\launcher-built-with.txt"         # recomplauncher.json's "done": there when the game is built, and with what

# Windows PowerShell's -File splits "--game=C:\Games" at the colon, so the words are read from the command line itself
function Read-Words {
    $all = [Environment]::GetCommandLineArgs(); $o = @{ game = ""; "disc-key" = "" }
    for ($i = [Array]::IndexOf($all, "-File") + 2; $i -lt $all.Count; $i++) {
        if ($all[$i] -match '^--([a-z-]+)(?:=(?s)(.*))?$') { $o[$Matches[1]] = if ($null -ne $Matches[2]) { $Matches[2] } else { "yes" } }
    }
    $o
}

# ---------------------------------------------------------------- how far it is

# Where each step begins (0 to 1): [1/5] to [5/5], the shaders; and the parts of the fifth. By the time they take, roughly
$global:PortRun = @{
    Steps = 0.0, 0.0, 0.01, 0.10, 0.15, 0.40, 0.95, 1.0; Parts = 0.40, 0.41, 0.49, 0.51, 0.54, 0.57, 0.75, 0.95, 0.95
    Step = 0; Part = 0; Title = "Getting ready"; Detail = ""; Files = @(); In = 0.0; Far = 0.0; Said = ""; When = [DateTime]::MinValue; Stopped = ""; Starter = $null
}
function Send-Line([string]$Line) { try { $lineOut.WriteLine($Line) } catch {} }
function Send-Progress([double]$Far, [string]$Text) {
    Send-Line ("progress " + $Far.ToString("0.000", [Globalization.CultureInfo]::InvariantCulture) + " " + ($Text -replace '\s+', ' ').Trim())
}

# Every line that Setup would show comes here (tools\player_text.ps1). $Passing: one that the next writes over
$global:PortTell = {
    param([string]$Text, [bool]$Passing)
    $r = $global:PortRun; $t = $Text.Trim()
    if (-not $t) { return }
    if ($t -match '^\[(\d)/5\] (.+)$') { $r.Step = [int]$Matches[1]; $r.Title = $Matches[2]; $r.Detail = ""; $r.In = 0.0 }
    elseif ($Passing) {
        $r.Detail = $t; $r.In = 0.0
        if ($t -match '(\d+(?:[.,]\d+)?)\s*(?:[KMG]?B)?\s+of\s+(\d+(?:[.,]\d+)?)') {
            $a, $b = $Matches[1, 2] | ForEach-Object { [double]::Parse($_.Replace(",", "."), [Globalization.CultureInfo]::InvariantCulture) }
            if ($b -gt 0) { $r.In = [Math]::Min(1.0, $a / $b) }
        } elseif ($t -match '(\d+)\s*%') { $r.In = [Math]::Min(1.0, [int]$Matches[1] / 100.0) }
        if ($r.Step -eq 4) { $name = ($t -split ':')[0]; if ($r.Files -notcontains $name) { $r.Files += $name } }
    } else {
        foreach ($l in $t -split '\r?\n') { Send-Line $l }
        if ($t -like "Setup stopped: *") { $r.Stopped = $t.Substring(15) }
        if ($t -like "preparing the shaders*") { $r.Step = 6; $r.Title = "Preparing the shaders for this PC's graphics card"; $r.Detail = ""; $r.In = 0.0 }
        elseif ($r.Step -eq 5 -and $t -match ': done( before| \()') { $r.Part++; $r.Detail = ""; $r.In = 0.0 }
        else { return }
    }
    $from = $r.Steps[$r.Step]; $to = $r.Steps[$r.Step + 1]; $in = $r.In
    if ($r.Step -eq 5) { $from = $r.Parts[$r.Part]; $to = $r.Parts[$r.Part + 1] }
    elseif ($r.Step -eq 4 -and $r.Files.Count) { $in = [Math]::Min(1.0, ($r.Files.Count - 1 + $in) / 12) }       # (about a dozen downloads)
    $r.Far = [Math]::Max($r.Far, $from + ($to - $from) * $in)                                                    # never backwards
    $say = if ($r.Detail) { "$($r.Title): $($r.Detail)" } else { $r.Title }
    if ($say -ne $r.Said -and (-not $Passing -or ([DateTime]::Now - $r.When).TotalMilliseconds -ge 500)) { Send-Progress $r.Far $say; $r.Said = $say; $r.When = [DateTime]::Now }
    # the launcher ends all of this step by itself; when only the .cmd was ended, this script and what it has started go with it
    if ($r.Starter -and $r.Starter.HasExited) { & "$env:SystemRoot\System32\taskkill.exe" /F /T /PID $PID | Out-Null }
}

function Stop-Step([int]$Code, [string]$Why) {
    $Why = ($Why -replace '\s+', ' ').Trim()
    if ($Code -in 71, 72) { Send-Line "wrong-input game $Why" }
    if ($Code -eq 84) { Send-Line "wrong-input disckey $Why" }
    Send-Progress $global:PortRun.Far "Stopped: $Why"
    try { [Console]::Error.WriteLine($Why) } catch {}
    exit $Code
}

# ---------------------------------------------------------------- the step

try {
    Send-Progress 0 "Looking at this PC and your game"
    foreach ($f in "tools\setup.ps1", "tools\start_game.ps1", "engine\CMakeLists.txt", "titles\BCUS98119.json") {
        if (-not [IO.File]::Exists((Join-Path $root $f))) { Stop-Step 70 "a part of the port is missing: $(Join-Path $root $f)" }
    }
    $given = Read-Words
    $with = $version = try { @([IO.File]::ReadAllLines((Join-Path $root "port-version.txt")))[1].Trim() } catch { "?" }
    $made = "work\port\build\InfamousRecomp.exe", "work\port\build\SDL3.dll", "eboot\EBOOT.elf", "game\disc\PS3_GAME\PARAM.SFO"
    $whole = -not @($made | Where-Object { -not [IO.File]::Exists((Join-Path $root $_)) }).Count -and
             @("InfamousGame.dll", "InfamousGame_v2.dll" | Where-Object { [IO.File]::Exists((Join-Path $root "work\port\build\$_")) }).Count
    if (-not $given["own-folders"] -and $whole -and $version -ne "?" -and [IO.File]::Exists($stamp) -and [IO.File]::ReadAllText($stamp).Trim() -ceq $with) { Send-Line "progress 1 Already built"; exit 0 }
    if ([IO.File]::Exists($stamp)) { [IO.File]::Delete($stamp) }                # a build that is cut short never looks finished

    if ($given["own-folders"]) { $env:RECOMPLAUNCHER_DATA = $null }              # (tools\start_game.ps1 finds the folder by itself)
    else {
        # the player's files belong into the launcher's folder from the start, whoever starts the game later
        if (-not $env:RECOMPLAUNCHER_DATA) { $env:RECOMPLAUNCHER_DATA = Join-Path $root "recompdata" }
        [void][IO.Directory]::CreateDirectory($env:RECOMPLAUNCHER_DATA)
    }
    try {
        $p = Get-Process -Id (Get-CimInstance Win32_Process -Filter "ProcessId=$PID" -Property ParentProcessId).ParentProcessId
        if ($p.ProcessName -eq "cmd") { [void]$p.Handle; $global:PortRun.Starter = $p }
        # the PC does not go to sleep while this script lives (ES_CONTINUOUS | ES_SYSTEM_REQUIRED)
        Add-Type -Namespace PortSetup -Name Power -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint flags);'
        [void][PortSetup.Power]::SetThreadExecutionState([uint32]2147483649)
    } catch {}

    $more = @{ Answer = "no" }
    if ($given.game) { $more.Game = $given.game }
    if ($given["disc-key"]) { $more.DiscKey = $given["disc-key"] }
    if ($given["link-game"]) { $more.LinkGame = $true }
    $global:PortStop = 0; $global:PortStopText = ""
    & (Join-Path $PSScriptRoot "setup.ps1") @more
    if ($LASTEXITCODE) {
        $why = if ($global:PortStopText) { $global:PortStopText } elseif ($global:PortRun.Stopped) { $global:PortRun.Stopped } else { "Setup ended with $LASTEXITCODE" }
        $code = if ($global:PortStop) { $global:PortStop } elseif ($why -match 'could not be downloaded|internet connection') { 74 } else { 79 }
        Stop-Step $code $why
    }
    [IO.File]::WriteAllText($stamp, "$with`r`n", $utf8)
    Send-Progress 1 "Ready to play"
    exit 0
} catch { Stop-Step 79 "Setup stopped: $($_.Exception.Message)" }
