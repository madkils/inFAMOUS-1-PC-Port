# Which copy of the game is this, and what is missing? inFAMOUS.exe asks as soon as one is chosen, before the long work begins. It only
# looks, for some seconds, without Python (that is not there yet). Setup looks again, all of it: tools\game_copy.py, by the same rules.
#   tools\check_game.ps1 -Game <folder | .iso | .pkg> [-Key <.dkey | .key | .ird | .rap>]
# Lines on its output, UTF-8. Only what is known is said:
#   kind: disc | store | image | package          (a disc's folder, a folder from the PlayStation Store, an .iso, a .pkg)
#   title: BCES00220      name: inFAMOUS      region: Europe      encrypted: yes | no
#   result: ok | needs | no
#   needs: disc-key | rap <content id>            (with "needs": a file that the player has to choose)
#   problem: <what is wrong, and what to do>      (with "needs" and "no")
#   note: <one more thing to know>
#   use: <path>                                   (with "no": this is what was meant)
# It ends with 0, also when the copy is no good; with 1 it could not look, and there is no "result".
param([string]$Game = "", [string]$Key = "")
$ErrorActionPreference = "Stop"
if ($ExecutionContext.SessionState.LanguageMode -ne "FullLanguage") { exit 1 }
$root = Split-Path -Parent $PSScriptRoot
$out = New-Object IO.StreamWriter ([Console]::OpenStandardOutput(), (New-Object Text.UTF8Encoding $false)); $out.AutoFlush = $true
$latin = [Text.Encoding]::GetEncoding(28591)
$regions = @{ U = "US"; E = "Europe"; A = "Asia"; H = "Asia"; J = "Japan"; K = "Korea" }      # (a title ID's third letter)

function Send([string]$Name, [string]$Text) { if ($Text) { $out.WriteLine("${Name}: " + ($Text -replace '\s+', ' ').Trim()) } }
# the end of the look
function Stop-Look([string]$Result, [string]$Problem = "", [string]$Needs = "", [string]$Use = "") {
    Send "result" $Result; Send "needs" $Needs; Send "problem" $Problem; Send "use" $Use
    throw (New-Object System.OperationCanceledException)
}
function Stop-No([string]$Problem, [string]$Use = "") { Stop-Look "no" $Problem "" $Use }

# ---------------------------------------------------------------- small readers

function Read-At($File, [long]$At, [int]$Count) {
    $b = New-Object byte[] $Count; $n = 0
    [void]$File.Seek($At, "Begin")
    while ($n -lt $Count -and ($k = $File.Read($b, $n, $Count - $n))) { $n += $k }
    if ($n -lt $Count) { [Array]::Resize([ref]$b, $n) }
    , $b
}
function Read-Head([string]$Path, [int]$Count) {
    $f = New-Object IO.FileStream ($Path, "Open", "Read", "ReadWrite, Delete")
    try { , (Read-At $f 0 $Count) } finally { $f.Close() }
}
function Get-Big([byte[]]$B, [int]$At, [int]$Count) { [decimal]$v = 0; for ($i = 0; $i -lt $Count; $i++) { $v = $v * 256 + $B[$At + $i] }; $v }
# How long one of the game's archives has to be, from its own table: the end of the file in it that begins last. -1: its table is not whole
# (tools\game_copy.py, archive_length, reads all of them)
function Get-ArchiveLength([string]$Path) {
    $f = New-Object IO.FileStream ($Path, "Open", "Read", "ReadWrite, Delete")
    try {
        $h = Read-At $f 0 32; if ($h.Length -lt 32) { return -1 }
        $table = [long](Get-Big $h 12 4); $entry = [int](Get-Big $h 16 4); $n = [int](Get-Big $h 20 4); $block = [long](Get-Big $h 24 4)
        if ($table -lt 32 -or $table -gt 64MB -or $entry -lt 30 -or -not $block -or 32 + [long]$n * $entry -gt $table) { return -1 }
        $t = Read-At $f 32 ([int]($table - 32)); if ($t.Length -lt $table - 32) { return -1 }
        $wide = 2; while ([Math]::Pow(256, $wide) -lt $block) { $wide++ }
        $last = -1; [long]$start = -1
        for ($i = 0; $i -lt $n; $i++) {
            $e = $i * $entry + 25; [long]$s = $t[$e] * 4294967296 + $t[$e + 1] * 16777216 + $t[$e + 2] * 65536 + $t[$e + 3] * 256 + $t[$e + 4]
            if ($s -gt $start) { $start = $s; $last = $i }
        }
        if ($last -lt 0) { return $table }
        $e = $last * $entry; $k = $n * $entry + [long](Get-Big $t ($e + 16) 4) * $wide; $end = $start
        for ($left = [long](Get-Big $t ($e + 20) 5); $left -gt 0; $left -= $block) {
            if ($k + $wide -gt $t.Length) { return -1 }
            $size = [long](Get-Big $t ([int]$k) $wide); $end += $(if ($size) { $size } else { $block }); $k += $wide
        }
        [Math]::Max($end, $table)
    } finally { $f.Close() }
}
function Get-Text([byte[]]$B, [int]$At, [int]$Count) { $latin.GetString($B, $At, [Math]::Max(0, [Math]::Min($Count, $B.Length - $At))).Split([char]0)[0].Trim() }

# The texts of a PARAM.SFO, an empty table when it is none
function Read-Sfo([byte[]]$B) {
    $t = @{}
    if ($B.Length -lt 20 -or $latin.GetString($B, 0, 4) -ne "$([char]0)PSF") { return $t }
    $keys = [BitConverter]::ToInt32($B, 8); $data = [BitConverter]::ToInt32($B, 12); $n = [BitConverter]::ToInt32($B, 16)
    try {
        for ($i = 0; $i -lt $n; $i++) {
            $e = 20 + 16 * $i; $k = $keys + [BitConverter]::ToUInt16($B, $e); $end = [Array]::IndexOf($B, [byte]0, $k)
            if ([BitConverter]::ToUInt16($B, $e + 2) -eq 0x0404) { continue }                      # (a number)
            $t[$latin.GetString($B, $k, $end - $k)] = [Text.Encoding]::UTF8.GetString($B, $data + [BitConverter]::ToInt32($B, $e + 12), [BitConverter]::ToInt32($B, $e + 4)).TrimEnd([char]0)
        }
    } catch {}                                                                                      # (damaged: what could be read)
    $t
}
function Read-SfoOf([string]$Folder) { try { Read-Sfo (Read-Head "$Folder\PARAM.SFO" 65536) } catch { @{} } }

# ---------------------------------------------------------------- which game

function Test-Name([string]$Title) { ($Title.Normalize("FormKC").ToLowerInvariant() -replace '[^a-z0-9]', '') -in "infamous", "infamoustm", "infamous1" }
function Send-Title([string]$Id, [string]$Title) {
    Send "title" $Id
    if ($Title) { Send "name" ($Title -replace "[$([char]0x2122)$([char]0xAE)]", "") }
    if ($Id.Length -eq 9) { Send "region" $regions[$Id.Substring(2, 1)] }
}
function Assert-Name([string]$Id, [string]$Title) {
    if (-not (Test-Name $Title)) { Stop-No "This is $(if ($Title) { $Title } else { 'something without a name' }) ($Id). The port is only for the first inFAMOUS, the whole game." }
}
function Send-Edition([string]$Id) {
    if ($Id -and -not [IO.File]::Exists("$root\titles\$Id.json")) { Send "note" "This edition ($Id) has hardly been tried yet. Setup looks first whether the port can work with it." }
}

# ---------------------------------------------------------------- the player's license for a copy from the PlayStation Store

# The content ID of the license that a program needs, "" when it opens without one (its "NPD" block: 1 and 2 need one, 3 does not)
function Get-LicenseOf([string]$Program) {
    $b = Read-Head $Program 65536
    if ($b.Length -lt 0x68 -or $latin.GetString($b, 0, 4) -ne "SCE$([char]0)") { return "" }
    $from = Get-Big $b 0x58 8
    if ($from -ge $b.Length) { return "" }
    $at = $latin.GetString($b).IndexOf("NPD$([char]0)", [int]$from, [StringComparison]::Ordinal)
    if ($at -lt 0 -or $at + 64 -gt $b.Length -or (Get-Big $b ($at + 8) 4) -notin 1, 2) { return "" }
    Get-Text $b ($at + 16) 48
}
function Assert-License([string]$Content, [string]$Copy) {
    if (-not $Content) { return }
    if ($Key -like "*.rap") {
        if ((New-Object IO.FileInfo $Key).Length -eq 16) { return }
        Stop-Look "needs" "$([IO.Path]::GetFileName($Key)) is no license: one is a file of 16 bytes. Choose $Content.rap, the file your PS3 or RPCS3 uses for this game." "rap $Content"
    }
    # beside the copy, one folder above, in "Sony files", and in the RPCS3 that the copy lies in
    $above = [IO.Path]::GetDirectoryName($Copy); $dirs = @($Copy, $above, "$root\Sony files")
    if ($above) { $hdd = [IO.Path]::GetDirectoryName($above); if ($hdd -and [IO.Directory]::Exists("$hdd\home")) { $dirs += [IO.Directory]::GetDirectories("$hdd\home") | ForEach-Object { "$_\exdata" } } }
    foreach ($d in $dirs) {
        if (-not $d -or -not [IO.Directory]::Exists($d)) { continue }
        foreach ($f in (New-Object IO.DirectoryInfo $d).GetFiles("*.rap")) { if ($f.Length -eq 16 -and $f.Name -like "*$($Content.Substring(7, 9))*") { return } }
    }
    Stop-Look "needs" "This copy is from the PlayStation Store and opens only with your own license for it. Choose the file $Content.rap, the one your PS3 or RPCS3 uses for this game." "rap $Content"
}

# ---------------------------------------------------------------- a folder

# "disc" or "store" and the folder, when there is a game right in $Dir
function Get-Kind([string]$Dir) {
    if (-not $Dir) { return }
    if ((Read-SfoOf "$Dir\PS3_GAME").Count) { return [pscustomobject]@{ Kind = "disc"; Dir = $Dir; Game = "$Dir\PS3_GAME" } }
    if (-not (Read-SfoOf $Dir).Count) { return }
    if ([IO.Path]::GetFileName($Dir) -eq "PS3_GAME") { return [pscustomobject]@{ Kind = "disc"; Dir = [IO.Path]::GetDirectoryName($Dir); Game = $Dir } }
    [pscustomobject]@{ Kind = "store"; Dir = $Dir; Game = $Dir }
}
# ... or in the folders around it, when it is one of the game's own
function Get-KindAround([string]$Dir) {
    for ($i = 0; $i -lt 3 -and $Dir; $i++) {
        $k = Get-Kind $Dir
        if ($k) { return $k }
        if ([IO.Path]::GetFileName($Dir) -notin "PS3_GAME", "USRDIR") { return }
        $Dir = [IO.Path]::GetDirectoryName($Dir)
    }
}

function Test-Folder([string]$Path) {
    $k = Get-KindAround $Path
    if (-not $k) {                                  # one folder deeper: the game before others
        $in = @([IO.Directory]::GetDirectories($Path) | Select-Object -First 500 | ForEach-Object { Get-Kind $_ })
        $k = $in | Sort-Object { -not (Test-Name (Read-SfoOf $_.Game)["TITLE"]) } | Select-Object -First 1
    }
    if (-not $k) {
        $all = @([IO.Directory]::GetFiles($Path)); $one = @($all | Where-Object { [IO.Path]::GetExtension($_) -in ".iso", ".pkg" })
        if ($one.Count -eq 1) { Stop-No "The game is in this folder as a file. Choose the file itself: $([IO.Path]::GetFileName($one[0]))" $one[0] }
        if ($one.Count) { Stop-No "There are several disc images or packages in this folder. Choose the file of the game itself." }
        if ([IO.Directory]::Exists("$Path\PS3_GAME")) { Stop-No "This copy is not whole: PS3_GAME\PARAM.SFO is missing or damaged. Copy the game again." }
        Stop-No "There is no game here. Choose the folder that holds PS3_GAME, a disc image (.iso), or a copy from the PlayStation Store (its folder or its .pkg)."
    }
    $sfo = Read-SfoOf $k.Game; $id = [string]$sfo["TITLE_ID"]; $cat = [string]$sfo["CATEGORY"]; $usr = "$($k.Game)\USRDIR"
    Send "kind" $k.Kind
    if ($cat -eq "SD" -or -not $id) { Stop-No "This is a save, not the game." }
    Send-Title $id $sfo["TITLE"]
    Assert-Name $id $sfo["TITLE"]
    $program = "$usr\EBOOT.BIN", "$usr\EBOOT.elf" | Where-Object { [IO.File]::Exists($_) } | Select-Object -First 1
    if ($k.Kind -eq "store" -and $id -notlike "NP*" -and $cat -ne "HG") {
        if ($program -and $cat -ne "GD" -and [IO.Directory]::Exists("$usr\cache")) { Stop-No "These are the files of the game's PS3_GAME folder. Name this folder PS3_GAME again, inside a folder of its own, and choose that one." }
        Stop-No "This is only an update, or what the disc has installed, not the game. Choose your copy of the disc."
    }
    if (-not $program) { Stop-No "This copy is not whole: USRDIR\EBOOT.BIN is missing. Copy the game again." }
    # The large files tell a whole, decrypted copy from one that is neither. How long each has to be it says itself: every pressing of the disc has other ones
    $known = @{}; $want = [ordered]@{}
    foreach ($a in ([IO.File]::ReadAllText("$root\titles\BCUS98119.json") | ConvertFrom-Json).archives) { $known[$a.path.Replace("/", "\")] = [long]$a.bytes }
    if ([IO.Directory]::Exists("$usr\cache\psarc")) { foreach ($f in [IO.Directory]::GetFiles("$usr\cache\psarc", "*.psarc*", "AllDirectories")) { $want[$f.Substring($usr.Length + 1)] = $true } }
    if (@($known.Keys | Where-Object { $want.Contains($_) }).Count) { foreach ($n in $known.Keys) { $want[$n] = $true } }         # (one without the other: it was cut off)
    if (-not $want.Count) { Stop-No "This copy is not whole: the game's large files (USRDIR\cache\psarc) are missing. Copy the game again." }
    foreach ($n in @($want.Keys)) {
        if (-not [IO.File]::Exists("$usr\$n")) { Stop-No "This copy is not whole: $n is missing. Copy the game again." }
        if ($latin.GetString((Read-Head "$usr\$n" 4)) -ne "PSAR") { Send "encrypted" "yes"; Stop-No "The files in this copy are still encrypted, or damaged ($n). The port needs a decrypted copy, as RPCS3 plays it, or the disc's .iso with its key file." }
        $has = (New-Object IO.FileInfo "$usr\$n").Length; $needs = if ($has -eq $known[$n]) { $has } else { Get-ArchiveLength "$usr\$n" }
        if ($needs -lt 0 -or $has -lt $needs) { Stop-No "This copy is not whole: $n does not have its right size. Copy the game again." }
    }
    Send "encrypted" "no"
    Assert-License (Get-LicenseOf $program) $k.Dir
    Send-Edition $id
    Stop-Look "ok"
}

# ---------------------------------------------------------------- a disc image: ISO 9660, with the Joliet names when it has them

function Get-IsoEntries($File, $Folder, [bool]$Joliet) {
    $b = Read-At $File ($Folder.Sector * 2048) ([int][Math]::Min($Folder.Size, 4MB)); $at = 0
    while ($at + 33 -lt $b.Length) {
        if (-not $b[$at]) { $at = ([Math]::Floor($at / 2048) + 1) * 2048; continue }                # (the rest of a sector is empty)
        $long = $b[$at + 32]; $name = if ($Joliet) { [Text.Encoding]::BigEndianUnicode.GetString($b, $at + 33, $long) } else { $latin.GetString($b, $at + 33, $long) }
        if ($b[$at + 33] -gt 1 -or $long -gt 1) { [pscustomobject]@{ Name = $name.Split(";")[0].TrimEnd("."); Dir = [bool]($b[$at + 25] -band 2); Sector = [long][BitConverter]::ToUInt32($b, $at + 2); Size = [long][BitConverter]::ToUInt32($b, $at + 10) } }
        $at += $b[$at]
    }
}
function Find-InIso($File, $Top, [bool]$Joliet, [string]$Path) {
    $e = $Top
    foreach ($part in $Path.Split("/")) { if ($e) { $e = Get-IsoEntries $File $e $Joliet | Where-Object { $_.Name -eq $part } | Select-Object -First 1 } }
    $e
}

function Test-Image([string]$Path) {
    Send "kind" "image"
    $f = New-Object IO.FileStream ($Path, "Open", "Read", "ReadWrite, Delete")
    try {
        $top = $null; $joliet = $false
        for ($n = 16; $n -lt 64; $n++) {
            $d = Read-At $f ($n * 2048) 2048
            if ($d.Length -lt 2048 -or $latin.GetString($d, 1, 5) -ne "CD001" -or $d[0] -eq 255) { break }
            $wide = $d[0] -eq 2 -and $latin.GetString($d, 88, 3) -in "%/@", "%/C", "%/E"
            if ($wide -or ($d[0] -eq 1 -and -not $top)) { $top = [pscustomobject]@{ Sector = [long][BitConverter]::ToUInt32($d, 158); Size = [long][BitConverter]::ToUInt32($d, 166) }; $joliet = $wide }
        }
        if (-not $top) { Stop-No "This file cannot be read as a disc image. It may not be whole yet: wait until its download or copy is done, or copy the disc again." }
        $sfoAt = Find-InIso $f $top $joliet "PS3_GAME/PARAM.SFO"
        if (-not $sfoAt) { Stop-No "This disc image holds no PS3 game, or it is not whole." }
        $sfo = Read-Sfo (Read-At $f ($sfoAt.Sector * 2048) ([int][Math]::Min($sfoAt.Size, 65536)))
        $id = if ($sfo.Count) { [string]$sfo["TITLE_ID"] } else { (Get-Text (Read-At $f 2048 48) 16 16) -replace '[^A-Z0-9]', '' }       # (every PS3 disc has it at its start, too, in the open)
        Send-Title $id $sfo["TITLE"]
        if ($sfo.Count) { Assert-Name $id $sfo["TITLE"] }
        $locked = -not $sfo.Count
        $todo = New-Object Collections.Queue; $todo.Enqueue((Find-InIso $f $top $joliet "PS3_GAME/USRDIR/cache/psarc"))
        for ($n = 0; $todo.Count -and $n -lt 200; $n++) {
            $e = $todo.Dequeue()
            if (-not $e) { continue }
            if ($e.Dir -or $n -eq 0) { Get-IsoEntries $f $e $joliet | ForEach-Object { $todo.Enqueue($_) }; continue }
            if ($e.Sector * 2048 + $e.Size -gt $f.Length) { Stop-No "This disc image is not whole: it ends inside $($e.Name). Wait until its download or copy is done, or copy the disc again." }
            if ($latin.GetString((Read-At $f ($e.Sector * 2048) 4)) -ne "PSAR") { $locked = $true }
        }
        Send "encrypted" $(if ($locked) { "yes" } else { "no" })
        if ($locked) {
            $base = [IO.Path]::Combine([IO.Path]::GetDirectoryName($Path), [IO.Path]::GetFileNameWithoutExtension($Path))
            $has = $Key -and $Key -notlike "*.rap"
            foreach ($e in ".dkey", ".key", ".ird") { $has = $has -or [IO.File]::Exists($base + $e) }
            if (-not $has -and $latin.GetString((Read-At $f 0xF71 15)) -ne "ncrypted 3K BLD") {       # (an image of a 3K3Y drive carries its key)
                Stop-Look "needs" "This disc image is encrypted, and its key is not beside it. Choose the key file: .dkey or .ird. It was made when the disc was copied." "disc-key"
            }
            Send "note" "Whether the key fits this disc shows when Setup unpacks the image."
        }
        Send-Edition $id
        Stop-Look "ok"
    } finally { $f.Close() }
}

# ---------------------------------------------------------------- a package from the PlayStation Store

function Test-Package([string]$Path, [byte[]]$B) {
    Send "kind" "package"
    $at = [int](Get-Big $B 8 4); $about = @{}
    for ($n = [int](Get-Big $B 12 4); $n -gt 0 -and $at + 8 -le $B.Length; $n--) {
        $long = [int](Get-Big $B ($at + 4) 4)
        if ($long -le 8 -and $at + 8 + $long -le $B.Length) { $about[[int](Get-Big $B $at 4)] = Get-Big $B ($at + 8) $long }
        $at += 8 + $long
    }
    $content = Get-Text $B 0x30 0x24
    if ($content.Length -lt 16) { Stop-No "This package cannot be read. Download it again." }
    $id = $content.Substring(7, 9)
    Send-Title $id ""
    if ($about[2] -eq 4) { Stop-No "This package is an update or an add-on, not the game. Choose the package of the game itself." }
    $end = (Get-Big $B 0x20 8) + (Get-Big $B 0x28 8); $has = (New-Object IO.FileInfo $Path).Length
    if ($has -lt $end) { Stop-No ("This package is not whole: {0:N0} MB of it are missing. Wait until its download is done, or download it again." -f [Math]::Ceiling(($end - $has) / 1MB)) }
    if ($about[1] -in 1, 2) { Assert-License $content ([IO.Path]::GetDirectoryName($Path)) }
    Send "note" "Which game is in a package shows only when Setup unpacks it."
    Stop-Look "ok"
}

# ----------------------------------------------------------------

try {
    $path = $Game.Trim().Trim('"')
    if ($path -match '^[A-Za-z]:$') { $path += "\" }
    if ($Key -and -not [IO.File]::Exists($Key)) { $Key = "" }
    if ($path.Length -gt 3) { $path = $path.TrimEnd("\") }
    if ([IO.Directory]::Exists($path)) { Test-Folder $path }
    if (-not [IO.File]::Exists($path)) { Stop-No "This is not there any more. Is its drive still connected?" }
    $ext = [IO.Path]::GetExtension($path); $b = Read-Head $path 65536
    if ($ext -in ".part", ".crdownload", ".download", ".partial", ".opdownload", ".!ut", ".!qB", ".aria2" -or -not $b.Length) { Stop-No "This file is not whole yet. Wait until its download or copy is done, then choose the finished file." }
    if ($latin.GetString($b, 0, [Math]::Min(4, $b.Length)) -eq "$([char]0x7F)PKG") { Test-Package $path $b }
    if ($ext -in ".zip", ".rar", ".7z") { Stop-No "This is a packed file. Unpack it first, then choose the folder or the .iso that comes out." }
    if ($ext -in ".dkey", ".ird", ".key", ".rap") { Stop-No "This is a key file, not the game. Choose the game first." }
    if ($ext -eq ".pkg") { Stop-No "This is not a package for the PS3." }
    if ($ext -ne ".iso") {
        $k = Get-KindAround ([IO.Path]::GetDirectoryName($path))
        if ($k) { Stop-No "This is only one file of the game. Choose its whole folder." $k.Dir }
    }
    Test-Image $path
} catch [System.OperationCanceledException] { exit 0 }
catch [UnauthorizedAccessException] { Send "result" "no"; Send "problem" "Windows does not let the port read this. Copy your game into a folder of your own, and choose it there."; exit 0 }
catch { Send "note" "This copy could not be looked at now. Setup looks at it when you press Install."; [Console]::Error.WriteLine("$($_.Exception.Message) $($_.InvocationInfo.PositionMessage)"); exit 1 }
