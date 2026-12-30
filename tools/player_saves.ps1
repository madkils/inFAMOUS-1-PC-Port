# The player's files: saves found in RPCS3 or in a folder, checked, copied in and backed up; the check of the game's archives.
# Dot-sourced by tools\start_game.ps1 and tools\setup_lib.ps1, after safe_paths.ps1.
# Copying only: nothing is ever moved out of, changed or deleted in the place a save comes from, and a save that a copy
# would replace goes to the backups first.
# $Facts: the "saves" part of the title file (Get-Title; the folders' name up to the number, the same of the saves the port keeps of each
# mission (docs/SAVES.md), the file the game keeps its state in, the bytes that one starts with). A save straight from a PS3 is encrypted: that file then starts with something else.

# What the port knows of the player's edition: Setup wrote it for this copy (tools\game_copy.py), or it is the American disc
function Get-Title([string]$Root) {
    $f = Join-Path $Root "work\edition\copy.json"
    if (-not [IO.File]::Exists($f)) { $f = Join-Path $Root "titles\BCUS98119.json" }
    [IO.File]::ReadAllText($f) | ConvertFrom-Json
}

function Get-FileSha([string]$Path) {
    $s = [IO.File]::Open($Path, "Open", "Read", "ReadWrite")
    try { -join ([Security.Cryptography.SHA256]::Create().ComputeHash($s) | ForEach-Object { $_.ToString("x2") }) } finally { $s.Close() }
}
function Read-Start([string]$Path, [int]$Count) {      # the file's first bytes as hex
    $b = New-Object byte[] $Count
    $s = [IO.File]::Open($Path, "Open", "Read", "ReadWrite")
    try { $n = $s.Read($b, 0, $Count) } finally { $s.Close() }
    -join ($b[0..($Count - 1)] | Select-Object -First $n | ForEach-Object { $_.ToString("X2") })
}

# One save folder -> what it is. Problem: "" = can be used, else why not.
function Get-Save([IO.DirectoryInfo]$Dir, $Facts) {
    $state = Join-Path $Dir.FullName $Facts.file; $sfo = Join-Path $Dir.FullName "PARAM.SFO"
    $r = [pscustomobject]@{ Name = $Dir.Name.ToUpperInvariant(); Path = $Dir.FullName; When = $null; Sha = ""; Problem = "" }
    if (-not $r.Name.StartsWith($Facts.prefix) -and -not $r.Name.StartsWith($Facts.missions)) { $r.Problem = "it belongs to another edition of the game ($($r.Name.Substring(0, [Math]::Min(9, $r.Name.Length)))), this one is $($Facts.prefix.Substring(0, 9))"; return $r }
    if (-not [IO.File]::Exists($state) -or -not [IO.File]::Exists($sfo)) {
        $half = @(".inf2-new", ".tmp" | Where-Object { @($Dir.GetFiles("*$_")).Count }).Count       # what a write that was cut short leaves (cellSaveData.c)
        $r.Problem = if ($half) { "the game or the PC ended while it was written for the first time. The game passes over it and goes on with the newest whole one" }
                     else { "PARAM.SFO or $($Facts.file) is missing in it" }
        return $r
    }
    try {
        $r.When = [IO.File]::GetLastWriteTime($sfo)
        if ((Read-Start $state ($Facts.starts_with.Length / 2)) -ne $Facts.starts_with) {
            $r.Problem = "it is encrypted, as a PS3 writes its saves. Decrypt it first with a save tool for the PS3, then try again"
            return $r
        }
        $r.Sha = Get-FileSha $state
    } catch { $r.Problem = "it cannot be read ($($_.Exception.Message))" }
    $r
}

# Every save of this game in a folder: the folder itself, or below it. Links are not followed, and the search has an end, so
# that a whole drive given by mistake does not hold the start up. Wrap in @().
function Find-Saves([string]$Folder, $Facts, [int]$Most = 4000) {
    if (-not $Folder -or -not [IO.Directory]::Exists($Folder)) { return }
    $name = '^[A-Z]{4}[0-9]{5}(' + [regex]::Escape($Facts.prefix.Substring(9)) + '|' + [regex]::Escape($Facts.missions.Substring(9)) + ')[0-9]{1,5}$'
    $todo = New-Object System.Collections.Queue
    $todo.Enqueue((New-Object IO.DirectoryInfo $Folder)); $seen = 0
    while ($todo.Count -and $seen++ -lt $Most) {
        $d = $todo.Dequeue()
        if ($d.Name -match $name) { Get-Save $d $Facts; continue }
        try { foreach ($s in $d.GetDirectories()) { if (-not (Test-Link $s)) { $todo.Enqueue($s) } } } catch {}
    }
}

# The same save under several users: the newest of each name
function Select-NewestSaves($Saves) {
    $Saves | Where-Object { $_ } | Group-Object Name | ForEach-Object { $_.Group | Sort-Object When -Descending | Select-Object -First 1 } | Sort-Object Name
}

# Where an RPCS3 keeps one of the console's folders (dev_hdd0, dev_flash): its config\vfs.yml may name another place
function Get-Rpcs3Folders([string]$Rpcs3, [string]$Name) {
    if (-not $Rpcs3 -or -not [IO.Directory]::Exists($Rpcs3)) { return }
    $yml = Join-Path $Rpcs3 "config\vfs.yml"
    $all = @()
    if ([IO.File]::Exists($yml)) {
        foreach ($l in [IO.File]::ReadAllLines($yml)) {
            if ($l -notmatch ('^\s*"?/' + $Name + '/?"?\s*:\s*(.+?)\s*$')) { continue }
            $v = $Matches[1].Trim('"', "'").Replace('/', '\')
            if ($v.StartsWith('$(EmulatorDir)', [StringComparison]::OrdinalIgnoreCase)) { $v = $v.Substring(14).TrimStart('\') }
            if ($v) { try { $all += [IO.Path]::Combine($Rpcs3, $v) } catch {} }
        }
    }
    @($all) + (Join-Path $Rpcs3 $Name) | Where-Object { [IO.Directory]::Exists($_) } | ForEach-Object { $_.TrimEnd('\') } | Select-Object -Unique
}

# The savedata folders of every user: of the RPCS3 in config.local.json and of %APPDATA%\rpcs3
function Get-Rpcs3SaveFolders([string]$Rpcs3) {
    foreach ($h in @(Get-Rpcs3Folders $Rpcs3 "dev_hdd0") + @(if ($env:APPDATA) { Get-Rpcs3Folders (Join-Path $env:APPDATA "rpcs3") "dev_hdd0" })) {
        $users = Join-Path $h "home"
        if (-not [IO.Directory]::Exists($users)) { continue }
        foreach ($u in [IO.Directory]::GetDirectories($users)) { $s = Join-Path $u "savedata"; if ([IO.Directory]::Exists($s)) { $s } }
    }
}

# The game's two big archives in a PS3_GAME folder: "" or what is wrong with them. They tell a whole, decrypted copy of the disc
# from one that was cut off or is still encrypted.
function Test-Archives([string]$Ps3Game, $Title) {
    foreach ($a in $Title.archives) {
        $f = Join-Path $Ps3Game ("USRDIR\" + $a.path.Replace("/", "\"))
        if (-not [IO.File]::Exists($f)) { return "A file of the game is missing: $f" }
        if ((Read-Start $f 4) -ne "50534152") {      # "PSAR"
            return "This file of the game is still encrypted or damaged: $f`r`nA decrypted copy of the disc is needed."
        }
        $n = (New-Object IO.FileInfo $f).Length
        if ($n -ne $a.bytes) { return "This file of the game is not whole: $f`r`nIt has $n bytes instead of $($a.bytes)." }
    }
    ""
}

# The files of one save folder into another. Only plain files: a save holds no folders.
function Copy-SaveFiles([string]$From, [string]$To) {
    $files = @((New-Object IO.DirectoryInfo $From).GetFiles() | Where-Object { -not (Test-Link $_) })
    if (($files | Measure-Object Length -Sum).Sum -gt 64MB) { throw "more than 64 MB in $From, that is no save" }
    [void][IO.Directory]::CreateDirectory($To)
    foreach ($f in $files) {
        $t = Join-Path $To $f.Name
        [void]$f.CopyTo($t, $true)
        [IO.File]::SetAttributes($t, [IO.FileAttributes]::Normal)
        [IO.File]::SetLastWriteTimeUtc($t, $f.LastWriteTimeUtc)       # the game goes on with the newest one
    }
}

# A copy of all saves in <Backups>\<date-time>, when they changed since the last one; the newest $Keep stay. Returns the new folder or "".
function Backup-Saves([string]$SaveDir, [string]$Backups, [int]$Keep = 20) {
    if (-not [IO.Directory]::Exists($SaveDir)) { return "" }
    $dirs = @((New-Object IO.DirectoryInfo $SaveDir).GetDirectories() | Sort-Object Name)
    $files = @($dirs | ForEach-Object { $_.GetFiles() })
    if (-not $files.Count) { return "" }
    $what = ($files | ForEach-Object { "$($_.Directory.Name)\$($_.Name) $($_.Length) $($_.LastWriteTimeUtc.Ticks)" }) -join "`n"
    [void][IO.Directory]::CreateDirectory($Backups)
    $old = @((New-Object IO.DirectoryInfo $Backups).GetDirectories() | Where-Object { $_.Name -match '^\d{8}-\d{6}$' } | Sort-Object Name -Descending)
    $list = if ($old.Count) { Join-Path $old[0].FullName "files.txt" } else { "" }
    if ($list -and [IO.File]::Exists($list) -and [IO.File]::ReadAllText($list) -ceq $what) { return "" }
    $at = Get-Date
    do { $to = Join-Path $Backups $at.ToString("yyyyMMdd-HHmmss"); $at = $at.AddSeconds(1) } while ([IO.Directory]::Exists($to))
    try {
        foreach ($d in $dirs) { Copy-SaveFiles $d.FullName (Join-Path $to $d.Name) }
        [IO.File]::WriteAllText((Join-Path $to "files.txt"), $what)    # last: a copy that was cut off is made again
    } catch { try { [IO.Directory]::Delete($to, $true) } catch {}; throw }      # (a full disk: not one more half copy at every start)
    foreach ($d in @($old | Select-Object -Skip ($Keep - 1))) { try { $d.Delete($true) } catch {} }
    $to
}

# The newest good copy of a save among the backups, or $null
function Find-BackupOf([string]$Name, [string]$Backups, $Facts) {
    if (-not [IO.Directory]::Exists($Backups)) { return }
    foreach ($b in (New-Object IO.DirectoryInfo $Backups).GetDirectories() | Where-Object { $_.Name -match '^\d{8}-\d{6}$' } | Sort-Object Name -Descending) {
        $d = New-Object IO.DirectoryInfo (Join-Path $b.FullName $Name)
        if ($d.Exists) { $s = Get-Save $d $Facts; if (-not $s.Problem) { return $s } }
    }
}

# These saves into the player's own. Each arrives whole or not at all. Returns how many were copied.
function Import-Saves($Saves, [string]$SaveDir, [string]$Backups, $Facts) {
    $n = 0
    $new = @($Saves | Where-Object {
        $have = Join-Path (Join-Path $SaveDir $_.Name) $Facts.file
        -not ([IO.File]::Exists($have) -and (Get-FileSha $have) -eq $_.Sha)
    })
    if (-not $new.Count) { return 0 }
    [void](Backup-Saves $SaveDir $Backups)
    [void][IO.Directory]::CreateDirectory($SaveDir)
    foreach ($s in $new) {
        $to = Join-Path $SaveDir $s.Name
        $part = Join-Path $Backups "coming-in"          # beside, not in the folder the game looks through
        if ([IO.Directory]::Exists($part)) { [IO.Directory]::Delete($part, $true) }
        Copy-SaveFiles $s.Path $part
        if (-not [IO.File]::Exists((Join-Path $part "PARAM.SFO")) -or (Get-FileSha (Join-Path $part $Facts.file)) -ne $s.Sha) { throw "the save $($s.Path) could not be copied whole; the one that was there stays" }
        $was = Join-Path $Backups "going-out"
        if ([IO.Directory]::Exists($was)) { [IO.Directory]::Delete($was, $true) }
        if ([IO.Directory]::Exists($to)) { [IO.Directory]::Move($to, $was) }
        [IO.Directory]::Move($part, $to)
        if ([IO.Directory]::Exists($was)) { [IO.Directory]::Delete($was, $true) }
        $n++
    }
    $n
}
