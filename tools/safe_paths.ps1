# Folder names with any character in them: spaces, umlauts, Arabic letters, [ ] ( ) & % ! ^ and long ones. Dot-sourced.
#   Get-GamePath <folder>    the same folder under a name the game can open. Its C file functions take the PC's own code page
#                            only, so a name with other letters becomes its short 8.3 name, or a link with a plain name
#   Get-BuildRoot <folder>   the same for the build tools (CMake, Ninja, compilers), which take less: a link with a plain name
#   Invoke-Cmd               cmd.exe for the two things only it does; every path goes to it in an environment variable
#                            between double quotes, so that no character of a name is ever read as a command
# The links are junctions (no administrator rights needed) in %LOCALAPPDATA%\inFAMOUS-port\b, else %ProgramData%, else the
# system drive. A junction is only another name: nothing is copied, and Remove-Junction takes the name away, never the folder.

function Invoke-Cmd([string]$Line, [string[]]$Paths = @()) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo (Join-Path $env:SystemRoot "System32\cmd.exe")
    # /s: cmd takes what is between the first and the last quote as it is; /v:off: "!" is never a variable; /d: no autorun
    $psi.Arguments = '/d /v:off /s /c "' + $Line + '"'
    for ($i = 0; $i -lt $Paths.Count; $i++) { $psi.EnvironmentVariables["INF1_P$($i + 1)"] = $Paths[$i] }
    $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    $p = [System.Diagnostics.Process]::Start($psi)
    $err = $p.StandardError.ReadToEndAsync()
    $out = $p.StandardOutput.ReadToEnd()
    $p.WaitForExit()
    [pscustomobject]@{ Code = $p.ExitCode; Text = ($out + $err.Result).Trim() }
}

function Test-Ascii([string]$Path) { $Path -match '^[\x20-\x7E]*$' }
# what the code page of this PC can hold: a name in other letters comes back as "????"
function Test-AnsiPath([string]$Path) { $e = [Text.Encoding]::Default; $e.GetString($e.GetBytes($Path)) -ceq $Path }

# Another name for something elsewhere? The attribute alone does not say it: every file and folder in OneDrive carries it too,
# and is as real as any other
function Test-Link($Item) { [bool]($Item -and ($Item.Attributes -band [IO.FileAttributes]::ReparsePoint) -and $Item.LinkType -in "Junction", "SymbolicLink") }
function Test-Junction([string]$Path) { Test-Link (Get-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue) }
# Not New-Item: Windows PowerShell reads [ ] in its -Target as a pattern
function New-Junction([string]$Link, [string]$Target) {
    $r = Invoke-Cmd 'mklink /J "%INF1_P1%" "%INF1_P2%"' @($Link, $Target)
    if ($r.Code -or -not (Test-Junction $Link)) { throw "mklink: $($r.Text)" }
}
function Remove-Junction([string]$Link) { if (Test-Junction $Link) { [IO.Directory]::Delete($Link, $false) } }

# An existing folder's short 8.3 name, or "" where the drive keeps none
function Get-ShortPath([string]$Path) {
    try { $s = [string](New-Object -ComObject Scripting.FileSystemObject).GetFolder($Path).ShortPath } catch { return "" }
    if ($s -and [IO.Directory]::Exists($s)) { $s } else { "" }
}

function Get-LinkFolders {
    if ($env:LOCALAPPDATA) { Join-Path $env:LOCALAPPDATA "inFAMOUS-port\b" }
    if ($env:ProgramData) { Join-Path $env:ProgramData "inFAMOUS-port\b" }
    if ($env:SystemDrive) { "$($env:SystemDrive)\inFAMOUS-port-b" }
}
# For tests: takes away the links that lead into $Below, and then the folders above that are empty, except those in $Keep
function Remove-LinksInto([string]$Below, [string[]]$Keep) {
    foreach ($b in Get-LinkFolders) {
        if (-not [IO.Directory]::Exists($b)) { continue }
        foreach ($l in [IO.Directory]::GetDirectories($b)) {
            if (([string]@((Get-Item -LiteralPath $l -Force).Target)[0]).StartsWith("$Below\", [StringComparison]::OrdinalIgnoreCase)) { Remove-Junction $l }
        }
        for ($d = $b; (Split-Path -Leaf $d) -match '^(b|inFAMOUS-port.*)$' -and $Keep -notcontains $d -and -not [IO.Directory]::GetFileSystemEntries($d).Count; $d = Split-Path -Parent $d) { [IO.Directory]::Delete($d, $false) }
    }
}

# A link with a plain name of at most $Most letters to $Path, the same one every time; "" when none can be made. A place that somebody else on this PC
# owns is not used: they could point the name at another folder.
function Get-PlainLink([string]$Path, [int]$Most) {
    $sha = [Security.Cryptography.SHA256]::Create()
    $id = -join ($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($Path.ToLowerInvariant()))[0..4] | ForEach-Object { $_.ToString("x2") })
    $me = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    foreach ($b in Get-LinkFolders) {
        $link = Join-Path $b $id
        if (-not (Test-PlainPath $link $Most)) { continue }
        try {
            [void][IO.Directory]::CreateDirectory($b)
            $owner = (Get-Acl -LiteralPath $b).GetOwner([Security.Principal.SecurityIdentifier]).Value
            if ($owner -notin $me, "S-1-5-32-544", "S-1-5-18") { continue }   # not me, the administrators or Windows
            if ([IO.Directory]::Exists($link) -or (Test-Junction $link)) {
                if (-not (Test-Junction $link)) { continue }                 # a folder of something else
                if (([string]@((Get-Item -LiteralPath $link -Force).Target)[0]).TrimEnd('\') -eq $Path) { return $link }
                Remove-Junction $link
            }
            New-Junction $link $Path
            return $link
        } catch { continue }
    }
    ""
}

# What every build tool takes as it is, and short enough that the build's deepest files stay under Windows' 260 characters
function Test-PlainPath([string]$Path, [int]$Most = 80) { $Path -match '^[A-Za-z]:\\[A-Za-z0-9 _.\-\\()]*$' -and $Path.Length -le $Most }
function Test-GamePath([string]$Path) { (Test-Ascii $Path) -and $Path.Length -le 140 }

# "" or why the port cannot live in this folder, before anything is written
function Test-PortFolder([string]$Path) {
    $to = "Move the port's folder to a drive of this PC, for example C:\Games\inFAMOUS"
    if ($Path -match '\\(Rar\$[^\\]*|7z[OES][0-9A-F]{6,}[^\\]*|Temp\d+_[^\\]*\.zip)(\\|$)') { return "The port was started from inside its zip file, and that folder is deleted again.`r`nUnpack the whole zip first (right-click it, Extract All), then start from the unpacked folder." }
    if ($Path.StartsWith("\\")) { return "The port lies on a network drive: $Path`r`nThe build tools and the game cannot work there. $to" }
    try { if ((New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($Path))).DriveType -eq "Network") { return "$([IO.Path]::GetPathRoot($Path)) is a network drive.`r`nThe build tools and the game cannot work there. $to" } } catch {}
    foreach ($w in $env:SystemRoot, $env:ProgramFiles, ${env:ProgramFiles(x86)}, $env:ProgramW6432) {
        if ($w -and "$Path\".StartsWith("$($w.TrimEnd('\'))\", [StringComparison]::OrdinalIgnoreCase)) { return "The port lies in $w. Windows lets only an administrator write there, and the port needs none.`r`n$to" }
    }
    ""
}
# The OneDrive folder that $Path lies in, or "" (Desktop and Documents often are in one)
function Get-CloudFolder([string]$Path) {
    foreach ($o in $env:OneDrive, $env:OneDriveConsumer, $env:OneDriveCommercial) {
        if ($o -and "$Path\".StartsWith("$($o.TrimEnd('\'))\", [StringComparison]::OrdinalIgnoreCase)) { return $o }
    }
    ""
}

function Get-GamePath([string]$Path) {
    $Path = [IO.Path]::GetFullPath($Path).TrimEnd('\')
    if (Test-GamePath $Path) { return $Path }
    $s = Get-ShortPath $Path
    if ($s -and (Test-GamePath $s)) { return $s }
    $s = Get-PlainLink $Path 100
    if ($s) { return $s }
    if (Test-AnsiPath $Path) { return $Path }
    throw "the game cannot open files in a folder with this name: $Path"
}
function Get-BuildRoot([string]$Path) {
    $Path = [IO.Path]::GetFullPath($Path).TrimEnd('\')
    if (Test-PlainPath $Path) { return $Path }
    $s = Get-PlainLink $Path 60
    if ($s) { return $s }
    throw "the build tools cannot work in a folder with this name: $Path"
}
