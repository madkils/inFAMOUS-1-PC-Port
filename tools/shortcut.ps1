# A shortcut to the game on the desktop, in the Start menu, or both. Only when the player asks for one: the window of inFAMOUS.exe, or by hand:
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\shortcut.ps1 [-Desktop] [-StartMenu]
#   -To <folder>   in this folder instead (tests)
# It starts inFAMOUS.exe or, where that is not there, "Play inFAMOUS.cmd". A shortcut of the same name that starts another folder's game stays
# as it is. Exit status: 0 = made, 1 = not; it says where, or why not.
param([switch]$Desktop, [switch]$StartMenu, [string]$To = "")
$ErrorActionPreference = "Stop"
$name = "inFAMOUS (PC port)"
$root = Split-Path -Parent $PSScriptRoot

# WScript.Shell, the usual way, cannot write a path with letters that the PC's old code page does not have (Arabic on a German PC). The
# Explorer's own objects can, but only change a shortcut that is there: so an empty one is written first (a header and nothing else)
function New-Shortcut([string]$Folder, [string]$Target) {
    $shell = New-Object -ComObject Shell.Application
    [void][IO.Directory]::CreateDirectory($Folder)
    for ($n = 1; ; $n++) {
        $file = "$name$(if ($n -gt 1) { " $n" }).lnk"; $path = Join-Path $Folder $file
        if (-not [IO.File]::Exists($path)) { break }
        $old = try { $shell.NameSpace($Folder).ParseName($file).GetLink.Path } catch { "" }
        if ($old -eq $Target -or -not $old -or -not [IO.File]::Exists($old)) { break }
    }
    $empty = New-Object byte[] 80
    ([byte[]](0x4C, 0, 0, 0, 1, 0x14, 2, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46, 0x80)).CopyTo($empty, 0); $empty[60] = 1
    [IO.File]::WriteAllBytes($path, $empty)
    try {
        $link = $shell.NameSpace($Folder).ParseName($file).GetLink
        $link.Path = $Target
        $link.WorkingDirectory = $root
        $link.Description = "inFAMOUS on this PC, built from your own copy"
        $game = Join-Path $root "work\port\build\InfamousRecomp.exe"
        if ($Target -like "*.cmd" -and [IO.File]::Exists($game)) { $link.SetIconLocation($game, 0) }
        $link.Save()
    } catch { [IO.File]::Delete($path); throw }
    $path
}

try {
    $target = @("inFAMOUS.exe", "Play inFAMOUS.cmd" | ForEach-Object { Join-Path $root $_ } | Where-Object { [IO.File]::Exists($_) })[0]
    if (-not $target) { throw "neither inFAMOUS.exe nor `"Play inFAMOUS.cmd`" is in $root" }
    $places = @(if ($To) { $To }; if ($Desktop) { [Environment]::GetFolderPath("DesktopDirectory") }; if ($StartMenu) { [Environment]::GetFolderPath("Programs") })
    if (-not $places) { throw "nobody said where: -Desktop, -StartMenu or both" }
    foreach ($p in $places) { "Shortcut made: $(New-Shortcut $p $target)" }
} catch { "The shortcut could not be made: $($_.Exception.Message)"; exit 1 }
