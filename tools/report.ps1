# "Make a report.cmd": puts the logs of the last start and of Setup into one zip file, without the names and folders of this PC, for a
# report on GitHub. It sends nothing: whoever reports looks into the zip and attaches it there.
#   tools\report.ps1 [-Out <folder>] [-Data <folder>] [-NoWindow]
#     -Out       where the zip goes; by itself the desktop
#     -Data      the player's own files; by itself %APPDATA%\inFAMOUS-port, or recompdata in the port's folder when RecompLauncher installed it
#     -NoWindow  do not open the Explorer at the zip
# In it: pc.txt (processor, memory, graphics cards and drivers, screens, Windows, version of the port, space), settings.ini, start.log, game.log,
# game-out.log, game-before.log, shaders.log, Setup's logs, how well the copy's program fits, and the text of the newest debug report (Ctrl+F4). Never a save, a picture or a file of the game.
# Taken out: the port's folder (<port>), the game's (<game>), the user's (<home>), of every other folder all but the file's name, the names of
# the user and the PC, of sound devices (they often carry their owner's name), e-mail addresses, addresses of computers.
param([string]$Out = "", [string]$Data = "", [switch]$NoWindow)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if (-not $Data) { $Data = Join-Path $root "recompdata"; if (-not [IO.Directory]::Exists($Data)) { $Data = Join-Path $env:APPDATA "inFAMOUS-port" } }
if (-not $Out) { $Out = [Environment]::GetFolderPath("Desktop") }
if (-not $Out) { $Out = Join-Path $root "work\reports" }
$Out = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)
$most = 6MB                                 # of a log: its first quarter and its newest rest

# ---------------------------------------------------------------- what is taken out
$opt = [Text.RegularExpressions.RegexOptions]"IgnoreCase, CultureInvariant"
$swaps = New-Object System.Collections.Generic.List[object]
function Add-Folder([string]$Path, [string]$As) {
    $p = "$Path".Trim().Trim('"').TrimEnd('\', '/')
    if ($p.Length -lt 4 -or $p -notmatch '^([a-z]:|[\\/]{2})[\\/]') { return }
    # either slash, one or two of them
    $rx = (@($p -split '[\\/]+' | Where-Object { $_ } | ForEach-Object { [regex]::Escape($_) }) -join '[\\/]+') -replace '^(?![a-z]:)', '[\\/]{2,}'
    $swaps.Add([pscustomobject]@{ Length = $p.Length; Rule = "(?<![\w])$rx(?![\w-])"; As = $As })
}
Add-Folder $root "<port>"
Add-Folder $Data "<data>"
Add-Folder $env:LOCALAPPDATA "<home>\AppData\Local"
Add-Folder $env:USERPROFILE "<home>"
try { Add-Folder (New-Object -ComObject Scripting.FileSystemObject).GetFolder($env:USERPROFILE).ShortPath "<home>" } catch {}
try { $d = Get-Item -LiteralPath (Join-Path $root "game\disc") -Force -ErrorAction Stop; if ($d.LinkType) { Add-Folder ([string]@($d.Target)[0]) "<game>" } } catch {}
try { Add-Folder ([string]([IO.File]::ReadAllText((Join-Path $root "config.local.json")) | ConvertFrom-Json).rpcs3) "<rpcs3>" } catch {}
$swaps = @($swaps | Sort-Object Length -Descending)

# whole words; names that say nothing about anybody stay, they are ordinary words of a log
$plain = "user", "users", "admin", "administrator", "desktop", "laptop", "home", "owner", "windows", "system", "public", "default", "game", "games", "port", "setup", "gamer", "player", "workgroup"
$names = @{}
foreach ($n in $env:USERNAME, [Environment]::UserName, $(if ($env:USERPROFILE) { Split-Path -Leaf $env:USERPROFILE })) { if ("$n".Length -gt 2 -and $n -notin $plain) { $names[$n] = "<user>" } }
foreach ($n in $env:COMPUTERNAME, [Environment]::MachineName, $env:USERDOMAIN) { if ("$n".Length -gt 2 -and $n -notin $plain -and -not $names[$n]) { $names[$n] = "<pc>" } }

function Hide-Private([string]$Text) {
    foreach ($s in $swaps) { $Text = [regex]::Replace($Text, $s.Rule, $s.As, $opt) }
    $r = {
        param($Rule, $As) [regex]::Replace($Text, $Rule, $As, $opt)
    }
    $Text = & $r '(?<![a-z])[a-z]:[\\/]+Users[\\/]+[^\\/:*?"<>|\r\n]+' '<home>'                                       # another account's
    # of any other folder only the last name; Windows' own and Program Files stay as they are
    $Text = & $r '(?<![a-z])[a-z]:[\\/]+(?!(Windows|Program Files( \(x86\))?)[\\/])([^\\/:*?"<>|\r\n]+[\\/]+)+' '<folder>\'
    $Text = & $r '(?<![\\\w:>])\\\\(?![.?]\\)[^\\/:*?"<>|\s]+\\([^\\/:*?"<>|\r\n]+\\)*' '<network>\'
    $Text = & $r '^(\[cellAudio\] (output: |  ))(?!system default)[^\r\n]+' '$1<sound device>'
    $Text = & $r '(PS3_AUDIO_DEVICE=)(?!: )[^\r\n]+?(: no such output[^\r\n]*)?(?=\r|\n|\z)' '$1<sound device>$2'
    $Text = & $r '^([^\r\n=]{0,80}(token|password|secret|api_?key)[^\r\n=]{0,40}=)[^\r\n]+' '$1<removed>'
    $Text = & $r '[\w.+-]+@[\w-]+(\.[\w-]+)+' '<e-mail>'
    $Text = & $r '\bS-1-5-21(-\d+)+' '<account>'
    $Text = & $r '(?<![\w.])(192\.168|10\.\d{1,3}|172\.(1[6-9]|2\d|3[01]))(\.\d{1,3}){2}(?![\w.])' '<address>'
    foreach ($n in $names.Keys | Sort-Object Length -Descending) { $Text = & $r "(?<![a-z0-9])$([regex]::Escape($n))(?![a-z0-9])" $names[$n] }
    $Text
}
$opt = $opt -bor [Text.RegularExpressions.RegexOptions]::Multiline

# a file that may still be written to; of a long one the start and the newest part. $null when it is not there
function Read-Log([string]$Path) {
    if (-not [IO.File]::Exists($Path)) { return $null }
    $f = New-Object IO.FileStream($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]"ReadWrite, Delete")
    try {
        $utf8 = New-Object Text.UTF8Encoding $false
        $get = { param([long]$n) $b = New-Object byte[] $n; $at = 0; while ($at -lt $n -and ($k = $f.Read($b, $at, $n - $at)) -gt 0) { $at += $k }; $utf8.GetString($b, 0, $at) }
        if ($f.Length -le $most) { return (& $get $f.Length) }
        $a = & $get ($most / 4); [void]$f.Seek(-($most * 3 / 4), [IO.SeekOrigin]::End); $z = & $get ($most * 3 / 4)
        # (cut at line ends: half a path is not recognised as one)
        $a.Substring(0, $a.LastIndexOf("`n") + 1) + "[report: $([Math]::Round(($f.Length - $most) / 1MB, 1)) MB left out here]`r`n" + $z.Substring($z.IndexOf("`n") + 1)
    } finally { $f.Dispose() }
}

# ---------------------------------------------------------------- this PC
function Get-Pc {
    $say = { param($What, $Get) $t = try { @(& $Get) -join "; " } catch { "" }; "${What}: $(if ($t) { $t } else { 'unknown' })" }
    & $say "port" {
        $v = try { @([IO.File]::ReadAllLines((Join-Path $root "port-version.txt"))) -join ", " } catch { "a copy of the repository" }
        $n = try { [regex]::Match([IO.File]::ReadAllText((Join-Path $root "port\CMakeLists.txt")), '(?m)^project\(\w+ VERSION ([\d.]+)').Groups[1].Value } catch { "" }
        "$n ($v)"
    }
    & $say "Windows" { Get-CimInstance Win32_OperatingSystem | ForEach-Object { "$($_.Caption), $($_.Version), $($_.OSArchitecture)" } }
    & $say "processor" { Get-CimInstance Win32_Processor | ForEach-Object { "$("$($_.Name)".Trim()), $($_.NumberOfCores) cores, $($_.NumberOfLogicalProcessors) threads" } }
    & $say "memory" { "{0:N0} GB" -f ((Get-CimInstance Win32_ComputerSystem).TotalPhysicalMemory / 1GB) }
    & $say "graphics" { Get-CimInstance Win32_VideoController | ForEach-Object { "$($_.Name), driver $($_.DriverVersion)$(if ($_.CurrentHorizontalResolution) { ", $($_.CurrentHorizontalResolution)x$($_.CurrentVerticalResolution) at $($_.CurrentRefreshRate) Hz" })" } }
    & $say "laptop" { if (@(Get-CimInstance Win32_Battery).Count) { "yes, it has a battery" } else { "no battery" } }
    & $say "drive of the port" { $d = New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($root)); "$($d.DriveFormat), {0:N0} GB free" -f ($d.AvailableFreeSpace / 1GB) }
    & $say "built" { $e = Get-Item -LiteralPath (Join-Path $root "work\port\build\InfamousRecomp.exe") -ErrorAction Stop; $e.LastWriteTime.ToString("yyyy-MM-dd HH:mm") }
}

# ---------------------------------------------------------------- the zip
$files = [ordered]@{ "pc.txt" = (Get-Pc) -join "`r`n" }
$from = [ordered]@{ "settings.ini" = Join-Path $Data "settings.ini" }
foreach ($n in "start.log", "game.log", "game-out.log", "game-before.log", "shaders.log") { $from[$n] = Join-Path $Data "logs\$n" }
$from["setup.log"] = Join-Path $root "work\logs\setup.log"
$from["edition.txt"] = Join-Path $root "work\edition\report.txt"          # how well this copy's program fits (tools\edition.py)
foreach ($f in @(try { Get-ChildItem -LiteralPath (Join-Path $root "work\logs") -File -Filter *.log -ErrorAction Stop | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 20 } catch {})) {
    if ($f.Name -ne "setup.log") { $from["setup\$($f.Name)".Replace("\", "/")] = $f.FullName }       # setup-before.log and one for each step
}
$debug = Join-Path $root "work\debug-reports"
if ([IO.Directory]::Exists($debug)) {
    $t = @(Get-ChildItem -LiteralPath $debug -Recurse -File -Filter *.txt | Sort-Object LastWriteTimeUtc -Descending)
    if ($t) { $from["debug-report.txt"] = $t[0].FullName }
}
$none = @()
foreach ($n in $from.Keys) { $t = try { Read-Log $from[$n] } catch { "[report: could not be read: $($_.Exception.Message)]" }; if ($null -ne $t) { $files[$n] = $t } else { $none += $n } }

[void][IO.Directory]::CreateDirectory($Out)
$zip = Join-Path $Out "inFAMOUS-report-$(Get-Date -Format 'yyyy-MM-dd-HHmmss').zip"
Add-Type -AssemblyName System.IO.Compression
$s = [IO.File]::Open($zip, [IO.FileMode]::CreateNew)
try {
    $z = New-Object IO.Compression.ZipArchive($s, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($n in $files.Keys) {
            $w = New-Object IO.StreamWriter($z.CreateEntry($n).Open(), (New-Object Text.UTF8Encoding $false))
            try { $w.Write((Hide-Private $files[$n])) } finally { $w.Dispose() }
        }
        # how a program is built that the port does not know yet, in hashes: no text of this PC's and nothing of the game (tools\edition.py)
        $shape = Join-Path $root "work\edition\program.shape"
        if ([IO.File]::Exists($shape) -and (New-Object IO.FileInfo $shape).Length -lt 8MB) {
            $b = [IO.File]::ReadAllBytes($shape); $w = $z.CreateEntry("edition.shape").Open()
            try { $w.Write($b, 0, $b.Length) } finally { $w.Dispose() }
            $files["edition.shape"] = ""
        }
    } finally { $z.Dispose() }
} finally { $s.Dispose() }

Hide-Private $files["pc.txt"]
""
"The report: $zip"
"In it: $(@($files.Keys) -join ', ')$(if ($none) { ". Not there: $($none -join ', ')" })"
"Names and folders of this PC are taken out. Look into it if you like, nothing was sent. Attach it to a report on GitHub (docs\TESTING.md)."
if (-not $NoWindow) { Start-Process explorer.exe "/select,`"$zip`"" }
exit 0
