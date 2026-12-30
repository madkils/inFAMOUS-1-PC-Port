# An update: the newest release goes over this folder, and the game is built again from what is here already. Linux: tools/update_port.py
#   tools\update_port.ps1 [-Console]   the window (inFAMOUS.exe --update) and F2 > Updates start it. -Console: for a window with nothing but text
#   -Undo                              takes back an update that was cut off. tools\start_game.ps1 does that before it plays
# It says what tools\recomplauncher.ps1 says ("progress <0..1> <text>" and plain lines) and ends with one of recomplauncher.json's "exit_codes".
#
# The version that is here only downloads, checks and unpacks. The rest is done by the NEW version's copy of this script, so that a fault in an
# old one never stands in the way:     update_port.ps1 -Root <the port's folder> -From <the new version, unpacked>
# That line is a promise to every version before: these words keep their meaning.
#
# work\update\download\  the zip, until the update has ended well: a second try does not download it again
#             new\       unpacked
#             before\    the way back: files\ (what was replaced or is not in the new version), new.txt (what came in addition), game\ (the
#                        built game) and a copy of this script. going.txt is there from the first change to the end: whoever finds it while
#                        nobody holds "lock" runs that copy with -Undo
# Never touched: the game, the player's files in %APPDATA% (a copy of saves and settings is made first), and whatever is no file of the port's.
param([string]$Root = "", [string]$From = "", [switch]$Undo, [switch]$Console)
$ErrorActionPreference = "Stop"
if ($ExecutionContext.SessionState.LanguageMode -ne "FullLanguage") { Write-Host "The administrator of this PC lets no script work here (AppLocker or App Control)."; exit 83 }
if (-not $Root) { $Root = Split-Path -Parent $PSScriptRoot }
$Root = [IO.Path]::GetFullPath($Root).TrimEnd('\')
$up = "$Root\work\update"; $before = "$up\before"; $going = "$before\going.txt"; $new = "$up\new"; $build = "$Root\work\port\build"

# ---------------------------------------------------------------- the way back
# Up to the line "the update": nothing out of the port's other files. After an update that was cut off they are half old, half new

function Invoke-Again([scriptblock]$Do) {           # a virus scanner holds a new file for a moment
    for ($i = 0; ; $i++) { try { & $Do; return } catch { if ($i -ge 20) { throw }; Start-Sleep -Milliseconds 250 } }
}
# A program that is running (the window that shows this) cannot be deleted, but it can get another name
function Remove-File([string]$Path) {
    if (-not [IO.File]::Exists($Path)) { return }
    Invoke-Again {
        [IO.File]::SetAttributes($Path, [IO.FileAttributes]::Normal)
        try { [IO.File]::Delete($Path) }
        catch { [void][IO.Directory]::CreateDirectory("$up\aside"); [IO.File]::Move($Path, "$up\aside\$([Guid]::NewGuid().ToString('N'))") }
    }
}
function Move-File([string]$A, [string]$B) {
    Remove-File $B
    Invoke-Again { [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($B)); [IO.File]::Move($A, $B) }
}
# Every file below a folder, as a path from there on. Links are not followed
function Get-Under([string]$Dir) {
    if (-not [IO.Directory]::Exists($Dir)) { return }
    $todo = New-Object System.Collections.Stack; $todo.Push((New-Object IO.DirectoryInfo $Dir))
    while ($todo.Count) {
        foreach ($e in $todo.Pop().GetFileSystemInfos()) {
            if ($e -is [IO.FileInfo]) { $e.FullName.Substring($Dir.Length + 1) }
            elseif ($e.Name -ne "__pycache__" -and -not (($e.Attributes -band [IO.FileAttributes]::ReparsePoint) -and (Get-Item -LiteralPath $e.FullName -Force).LinkType)) { $todo.Push($e) }
        }
    }
}
function Remove-Tree([string]$Dir) {
    foreach ($f in @(Get-Under $Dir)) { Remove-File "$Dir\$f" }
    if ([IO.Directory]::Exists($Dir)) { Invoke-Again { [IO.Directory]::Delete($Dir, $true) } }
}
# The built game: the programs and libraries at the top of the build folder
function Get-Programs([string]$Dir) {
    if ([IO.Directory]::Exists($Dir)) { [IO.Directory]::GetFiles($Dir) | ForEach-Object { [IO.Path]::GetFileName($_) } | Where-Object { $_ -match '\.(exe|dll)$' } }
}
function Enter-Lock {
    [void][IO.Directory]::CreateDirectory($up)
    try { [IO.File]::Open("$up\lock", "OpenOrCreate", "ReadWrite", "None") } catch [IO.IOException] { $null }
}
# Cut off itself, it goes on the next time: every step can be done twice
function Undo-Update {
    foreach ($f in [IO.File]::ReadAllLines("$before\new.txt")) { if ($f) { Remove-File "$Root\$f" } }
    foreach ($f in @(Get-Under "$before\files")) { Move-File "$before\files\$f" "$Root\$f" }
    foreach ($f in @(Get-Programs $build)) { if (-not [IO.File]::Exists("$before\game\$f")) { Remove-File "$build\$f" } }
    foreach ($f in @(Get-Programs "$before\game")) { Invoke-Again { [IO.File]::Copy("$before\game\$f", "$build\$f.part", $true) }; Move-File "$build\$f.part" "$build\$f" }
    # the translated code may be the new version's, or half of it: the next build begins with it
    $s = "$Root\work\setup.json"
    if ([IO.File]::Exists($s)) { Invoke-Again { [IO.File]::WriteAllText($s, ([IO.File]::ReadAllText($s) -replace '("stamp"\s*:\s*")[^"]*', '$1')) } }
    Remove-File $going
    try { Remove-Tree $before } catch {}
}
# Everything is in place, and it was built since (by hand, or it was cut off at the very end): that update has only to be ended
function Test-Done {
    try { $v = [IO.File]::ReadAllLines("$Root\port-version.txt")[1].Trim(); $v -and [IO.File]::ReadAllText($going).Contains("in place") -and [IO.File]::ReadAllText("$Root\work\launcher-built-with.txt").StartsWith($v) } catch { $false }
}
# What the new version does not have goes to work\left-over: it may be the player's
function Complete-Update {
    foreach ($f in @(Get-Under "$before\files")) { if (-not [IO.File]::Exists("$Root\$f")) { Move-File "$before\files\$f" "$Root\work\left-over\$f" } }
    Remove-File $going
    foreach ($d in $before, $new, "$up\download") { try { Remove-Tree $d } catch {} }
    foreach ($f in @(Get-Under "$up\aside")) { try { [IO.File]::Delete("$up\aside\$f") } catch {} }          # (what is still running stays until the next time)
}

if ($Undo) {
    if (-not [IO.File]::Exists($going)) { exit 0 }
    $lock = Enter-Lock
    if (-not $lock) { exit 69 }                     # the update is at work
    $code = 0
    try { if (Test-Done) { Complete-Update } else { Write-Host "An update was cut off. The version from before it is put back."; Undo-Update } }
    catch { Write-Host "It could not be put back: $($_.Exception.GetBaseException().Message)"; $code = 79 }
    $lock.Close()
    exit $code
}
if (-not $From -and [IO.File]::Exists($going)) {
    & "$before\update_port.ps1" -Root $Root -Undo
    if (-not $LASTEXITCODE) { & $PSCommandPath @PSBoundParameters; exit $LASTEXITCODE }       # (this file may be another one now)
    if ($LASTEXITCODE -ne 69) { exit $LASTEXITCODE }
}

# ---------------------------------------------------------------- the update

foreach ($f in "setup_lib.ps1", "update_lib.ps1") {
    if (-not [IO.File]::Exists("$PSScriptRoot\$f")) { Write-Host "A part of the port is missing: $PSScriptRoot\$f"; exit 70 }
    . "$PSScriptRoot\$f"
}
$utf8 = New-Object Text.UTF8Encoding $false
$lineOut = New-Object IO.StreamWriter ([Console]::OpenStandardOutput(), $utf8); $lineOut.AutoFlush = $true
$far = 0.0; $said = ""; $size = 0L; $lock = $null

function Send-Progress([double]$Far, [string]$Text) {
    $script:far = [Math]::Max($script:far, $Far)
    if ($Console) { Show-Progress ("{0,3:N0} %  {1}" -f (100 * $script:far), $Text) }
    else { try { $lineOut.WriteLine("progress " + $script:far.ToString("0.000", [Globalization.CultureInfo]::InvariantCulture) + " " + ($Text -replace '\s+', ' ').Trim()) } catch {} }
}
# what setup_lib.ps1 says while it downloads
$global:PortTell = if ($Console) { $null } else { {
    param([string]$Text, [bool]$Passing)
    if (-not $Passing) { try { $lineOut.WriteLine($Text) } catch {} }
    elseif ($Text -match ': (\d+) MB$' -and $script:size) { Send-Progress (0.01 + 0.09 * [Math]::Min(1, [long]$Matches[1] * 1MB / $script:size)) "Downloading the new version:$($Matches[0].Substring(1)) of $([Math]::Ceiling($script:size / 1MB)) MB" }
} }
function Open-Log([bool]$New) {
    [void][IO.Directory]::CreateDirectory("$Root\work\logs")
    $script:log = New-Object IO.StreamWriter ("$Root\work\logs\update.log", (-not $New), $utf8); $script:log.AutoFlush = $true
    Write-Log "$(Get-Date -Format s) $PSCommandPath"
}

# Another of the port's scripts; what it says goes on from here, its progress between $Start and 1. Returns its exit code, never 1
function Invoke-Script([string]$File, [string[]]$Words, [double]$Start) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo (Join-Path $PSHOME "powershell.exe")
    $psi.Arguments = (@("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $File) + $Words | ForEach-Object { ConvertTo-Argument $_ }) -join " "
    $psi.UseShellExecute = $false                   # in this window: closing it ends all of it
    $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true; $psi.StandardOutputEncoding = $utf8
    $p = [System.Diagnostics.Process]::Start($psi)
    $err = $p.StandardError.ReadToEndAsync(); $script:said = ""
    while ($null -ne ($l = $p.StandardOutput.ReadLine())) {
        if ($l -match '^progress (\d(?:\.\d+)?) (.*)$') {
            if ($Matches[2] -match '^Stopped: (.+)$') { $script:said = $Matches[1] }
            else { Send-Progress ($Start + (1 - $Start) * [double]::Parse($Matches[1], [Globalization.CultureInfo]::InvariantCulture)) $Matches[2] }
        } elseif ($l.Trim()) { Say $l }
    }
    $p.WaitForExit()
    if ($p.ExitCode -and -not $script:said) { $script:said = ([string]($err.Result.Trim() -split '\r?\n')[0]).Trim(); if (-not $script:said) { $script:said = "It ended with $($p.ExitCode)." } }
    if ($p.ExitCode -in @(0, 69) + 70..85) { $p.ExitCode } else { 79 }
}

function Get-StopCode($What) {
    if ($global:PortStop) { $global:PortStop } elseif (($What.Exception.GetBaseException().HResult -band 0xFFFF) -in 39, 112) { 73 } else { 79 }        # (39, 112: the drive is full)
}

function Assert-GameClosed {
    $exe = "$build\InfamousRecomp.exe"
    for ($i = 0; [IO.File]::Exists($exe); $i++) {
        try { [IO.File]::Open($exe, "Open", "ReadWrite", "None").Close(); return }
        catch [UnauthorizedAccessException] { return }
        catch [IO.IOException] { if ($i -ge 10) { Stop-Start "The game is open. Close it, then start the update again." -Code 69 }; Start-Sleep -Milliseconds 500 }      # (it may be ending just now)
    }
}

# The newest release into work\update\new, or $false: there is nothing newer
function Get-NewVersion([string]$Mine) {
    Send-Progress 0 "Asking GitHub for the newest version"
    try { $r = Get-NewestRelease "" 30000 } catch { Stop-Start "GitHub could not be reached: $($_.Exception.GetBaseException().Message)" -Code 74 }
    if ($r.Code -eq 404) { Stop-Start "There is no release on GitHub yet." -Code 74 }
    if ($r.Code -ne 200) { Stop-Start "GitHub answered $($r.Code). Try again later." -Code 74 }
    $tag = [string]$r.Release.tag_name; $version = ConvertTo-Version $tag; $zip = Get-PortZip $r.Release
    if ($version -and $version -le (ConvertTo-Version $Mine)) { return $false }
    if (-not $version -or -not $zip) { Stop-Start "The newest version ($tag) has no file for Windows yet. Try again later." -Code 74 }
    # (put together from two pieces: tools\tests\test_export.py wants a hash beside every fixed address)
    if ($script:Api -like "https:*" -and -not $zip.Url.StartsWith("https://github.com/$($script:Repo)/releases/" + "download/", [StringComparison]::Ordinal)) { Stop-Start "The file of $tag is not among this port's own on GitHub: not used." -Code 74 }
    if ((Get-FreeBytes $Root) -lt 5 * $zip.Size + 500MB) { Stop-Start "There is not enough room on the drive for the update: $([Math]::Ceiling((5 * $zip.Size + 500MB) / 1MB)) MB." -Code 73 }

    Say "New version: $tag, $($zip.Name), $([Math]::Ceiling($zip.Size / 1MB)) MB"
    $file = "$up\download\$($zip.Name)"; $script:size = $zip.Size
    [void][IO.Directory]::CreateDirectory("$up\download")
    if (-not [IO.File]::Exists($file) -or (Get-FileSha $file) -ne $zip.Sha256) {
        try { Save-File $zip.Url $file "the new version" $zip.Sha256 $(if ($script:Api -like "https:*") { 3 } else { 0 }) }
        catch { Stop-Start $_.Exception.GetBaseException().Message -Code 74 }
    }
    if ((New-Object IO.FileInfo $file).Length -ne $zip.Size) { Stop-Start "$($zip.Name) does not have the size that GitHub names: not used." -Code 74 }

    Send-Progress 0.10 "Unpacking the new version"
    Remove-Tree $new
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $z = [IO.Compression.ZipFile]::OpenRead($file)
    try {
        $longest = ($z.Entries | ForEach-Object { $_.FullName.Length } | Measure-Object -Maximum).Maximum
        if ("$before\files\".Length + $longest -ge 258) { Stop-Start "The name of the port's folder is too long for an update: $Root", "Move the folder to a shorter one, for example C:\Games\inFAMOUS, then start the update again." -Code 78 }
        foreach ($e in $z.Entries) {
            $to = [IO.Path]::GetFullPath("$new\$($e.FullName)")
            if (-not $to.StartsWith("$new\", [StringComparison]::OrdinalIgnoreCase)) { Stop-Start "$($zip.Name) holds a file that would land outside its folder: not used." -Code 74 }
            if (-not $e.Name) { continue }
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($to))
            [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $to, $true)
        }
    } finally { $z.Dispose() }
    foreach ($f in "tools\update_port.ps1", "tools\recomplauncher.ps1", "tools\setup.ps1", "engine\CMakeLists.txt") {
        if (-not [IO.File]::Exists("$new\$f")) { Stop-Start "$($zip.Name) is not whole ($f is missing): not used." -Code 74 }
    }
    if ((ConvertTo-Version (Read-PortVersion $new)) -ne $version -or -not [IO.File]::ReadAllText("$new\tools\update_port.ps1").Contains('[string]$From')) { Stop-Start "$($zip.Name) is not the version it is named after: not used." -Code 74 }
    $true
}

# The saves and settings are not touched by an update. The copy is for a new version that would do something wrong with them
function Save-PlayerFiles {
    $data = Join-Path $env:APPDATA "inFAMOUS-port"
    try {
        [void](Backup-Saves "$data\gamedata\dev_hdd0\home\00000001\savedata" "$data\saves-backup")
        foreach ($f in "settings.ini", "input.toml") {
            if ([IO.File]::Exists("$data\$f")) { [void][IO.Directory]::CreateDirectory("$data\before-update"); [IO.File]::Copy("$data\$f", "$data\before-update\$f", $true) }
        }
    } catch { Say "No new copy of your saves and settings this time: $($_.Exception.GetBaseException().Message)" }
}

# $From over $Root. From going.txt on, every way out of here but the last one leads through Undo-Update
function Install-NewVersion {
    Send-Progress 0.12 "Keeping a copy of your saves and settings"
    Save-PlayerFiles
    Send-Progress 0.13 "Comparing the new version with this one"
    # the player's, or made here: nothing of a zip goes there
    $theirs = '^(game|work|eboot|firmware|deps|tools-cache|saves-backup|import-saves|recompdata|mods|play|Sony files)\\|^(config\.local\.json|settings\.ini|input\.toml|port-version\.txt)$'
    $all = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    $change = New-Object System.Collections.Generic.List[string]; $add = New-Object System.Collections.Generic.List[string]; $gone = New-Object System.Collections.Generic.List[string]
    foreach ($f in @(Get-Under $From)) {
        if ($f -match $theirs) { continue }
        [void]$all.Add($f)
        $a = New-Object IO.FileInfo "$From\$f"; $b = New-Object IO.FileInfo "$Root\$f"
        if (-not $b.Exists) { $add.Add($f) }
        elseif ($a.Length -ne $b.Length -or (Get-FileSha $a.FullName) -ne (Get-FileSha $b.FullName)) { $change.Add($f) }       # (the others keep their time: nothing is compiled again for them)
    }
    # The build takes every source file it finds, so what the new version does not have must not stay there
    foreach ($d in "engine", "port", "natives", "titles", "ready") {
        if ([IO.Directory]::Exists("$From\$d")) { foreach ($f in @(Get-Under "$Root\$d")) { if (-not $all.Contains("$d\$f")) { $gone.Add("$d\$f") } } }
    }
    $dirs = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($f in @($change) + @($add)) { for ($d = [IO.Path]::GetDirectoryName($f); $d -and $dirs.Add($d); $d = [IO.Path]::GetDirectoryName($d)) {} }
    foreach ($d in $dirs) { if (Test-Junction "$Root\$d") { Stop-Start "$Root\$d is a link to another folder. An update does not write there: put the port's own folder back in its place." -Code 78 } }

    Remove-Tree $before
    foreach ($d in "files\work", "game") { [void][IO.Directory]::CreateDirectory("$before\$d") }
    foreach ($f in @(Get-Programs $build)) { [IO.File]::Copy("$build\$f", "$before\game\$f") }
    foreach ($f in "port-version.txt", "work\launcher-built-with.txt") { if ([IO.File]::Exists("$Root\$f")) { [IO.File]::Copy("$Root\$f", "$before\files\$f") } }
    [IO.File]::Copy($PSCommandPath, "$before\update_port.ps1")
    [IO.File]::WriteAllLines("$before\new.txt", $add)
    $was = Read-PortVersion $Root; $is = Read-PortVersion $From; $code = 0
    $script:said = ""
    try {
        [IO.File]::WriteAllText($going, "$was to $is`r`n")
        Send-Progress 0.14 "Putting the new version in place"
        $now = [DateTime]::UtcNow
        foreach ($f in $gone) { Move-File "$Root\$f" "$before\files\$f" }
        foreach ($f in $change) { Move-File "$Root\$f" "$before\files\$f"; Move-File "$From\$f" "$Root\$f" }
        foreach ($f in $add) { Move-File "$From\$f" "$Root\$f" }
        foreach ($f in @($change) + @($add)) { Invoke-Again { [IO.File]::SetLastWriteTimeUtc("$Root\$f", $now) } }
        Invoke-Again { [IO.File]::Copy("$From\port-version.txt", "$Root\port-version.txt", $true) }
        [IO.File]::WriteAllText($going, "$was to $is`: in place`r`n")
        Say "$($change.Count) files changed, $($add.Count) are new, $($gone.Count) are not in this version any more$(if ($gone.Count) { ' (they are in work\left-over)' })"

        $code = Invoke-Script "$Root\tools\recomplauncher.ps1" @("--prepare", "--own-folders") 0.15
    } catch {
        $script:said = $_.Exception.GetBaseException().Message; $code = Get-StopCode $_
        Write-Log "$($script:said)`r`n$($_.ScriptStackTrace)"
    }
    if ($code) {
        $why = $script:said.TrimEnd(". ") + "."
        Send-Progress $script:far "Putting the version from before back"
        try { Undo-Update; $why += " The version you had ($was) is back: you can play it, and update later." }
        catch { $why += " The version you had could not be put back: $($_.Exception.GetBaseException().Message). The next start of the game tries it again." }
        Stop-Start $why -Code $code
    }
    Complete-Update
    Send-Progress 1 "Ready to play: $is"
}

$code = 0; $global:PortStop = 0
try {
    if (-not $From) {
        switch (Get-UpdatesBy $Root) {
            "recomplauncher" { Stop-Start "RecompLauncher installed this copy and installs its new versions, too." -Code 79 }
            "git" { Stop-Start "This folder is a git checkout: update it with git." -Code 79 }
            "none" { Stop-Start "This folder does not say which version it is (port-version.txt), so it cannot be updated. Unpack the newest zip into a new folder." -Code 79 }
        }
    }
    $lock = Enter-Lock
    if (-not $lock) { Stop-Start "An update is at work in this folder already." -Code 69 }
    Open-Log (-not $From)
    Assert-GameClosed
    if ($From) { $From = [IO.Path]::GetFullPath($From).TrimEnd('\'); Install-NewVersion }
    elseif (Get-NewVersion (Read-PortVersion $Root)) {
        $lock.Close(); $script:log.Close(); $script:log = $null         # the new version's own script has them from here on
        $code = Invoke-Script "$new\tools\update_port.ps1" @("-Root", $Root, "-From", $new) 0
        if ([IO.File]::Exists($going)) {                                # it did not come to its end
            & "$before\update_port.ps1" -Root $Root -Undo | Out-Null
            if (-not $code) { $code = 79 }
        }
        if ($code) { Stop-Start $script:said -Code $code }
    } else { Send-Progress 1 "This is the newest version already: $(Read-PortVersion $Root)" }
} catch {
    $code = Get-StopCode $_
    $why = ($_.Exception.GetBaseException().Message -replace '\s+', ' ').Trim()
    Write-Log "Stopped ($code): $why`r`n$($_.ScriptStackTrace)"
    if ($Console) { Say ""; Say "The update stopped: $why" }
    else { Send-Progress $script:far "Stopped: $why"; try { [Console]::Error.WriteLine($why) } catch {} }
} finally {
    if ($lock) { $lock.Close() }
    if ($script:log) { $script:log.Close(); $script:log = $null }
}
if ($Console) {
    Write-Host ""
    if (-not $code) {
        if (Read-YesNo "Start the game now?") { $psi = New-Object System.Diagnostics.ProcessStartInfo "$Root\Play inFAMOUS.cmd"; $psi.WorkingDirectory = $Root; [void][System.Diagnostics.Process]::Start($psi) }
    } else { try { if (-not [Console]::IsInputRedirected) { Write-Host "Press Enter to close this window."; [void][Console]::ReadLine() } } catch {} }
}
exit $code
