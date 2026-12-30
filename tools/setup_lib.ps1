# The parts of Setup (tools\setup.ps1), each usable and testable alone. Dot-sourced. Nothing in here asks a question.
# Every program is started with ProcessStartInfo and quoted arguments, or through Invoke-Cmd (safe_paths.ps1): no name of a
# folder is ever part of a command.
foreach ($f in "player_text.ps1", "safe_paths.ps1", "player_saves.ps1") { . (Join-Path $PSScriptRoot $f) }

# ---------------------------------------------------------------- programs and downloads

# an argument, quoted the way Windows takes it apart again
function ConvertTo-Argument([string]$s) {
    if ($s -and $s -notmatch '[\s"]') { return $s }
    '"' + (($s -replace '(\\*)"', '$1$1\"') -replace '(\\+)$', '$1$1') + '"'
}

# Runs a program, its lines on the screen and in the log ("progress: ..." writes over itself, and the minutes count while it says
# nothing). $OnLine: called with every line. A failure throws the last line it said.
function Invoke-Tool([string]$Exe, [string[]]$Arguments, [string]$Doing = "", [scriptblock]$OnLine = $null, [hashtable]$Set = @{}) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo $Exe
    $psi.Arguments = ($Arguments | ForEach-Object { ConvertTo-Argument $_ }) -join " "
    $psi.UseShellExecute = $false; $psi.CreateNoWindow = $false      # in this window: closing it ends the program and all it started
    $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = $psi.StandardErrorEncoding = New-Object Text.UTF8Encoding $false
    $psi.EnvironmentVariables["PYTHONUTF8"] = "1"; $psi.EnvironmentVariables["PYTHONUNBUFFERED"] = "1"
    foreach ($k in $Set.Keys) { $psi.EnvironmentVariables[$k] = [string]$Set[$k] }
    Write-Log "> $Exe $($psi.Arguments)"
    try { $p = [System.Diagnostics.Process]::Start($psi) }
    catch { throw "Windows does not start ${Exe}: $($_.Exception.GetBaseException().Message) (An antivirus program or a rule of this PC's administrator may hold it back.)" }
    try {
        $t0 = Get-Date; $last = ""; $read = @($p.StandardOutput, $p.StandardError); $wait = @($read[0].ReadLineAsync(), $read[1].ReadLineAsync())
        while ($wait[0] -or $wait[1]) {
            [void][Threading.Tasks.Task]::WaitAny([Threading.Tasks.Task[]]@($wait | Where-Object { $_ }), 1000)
            $any = $false
            foreach ($i in 0, 1) {
                while ($wait[$i] -and $wait[$i].IsCompleted) {
                    $l = $wait[$i].Result
                    if ($null -eq $l) { $wait[$i] = $null; break }
                    $wait[$i] = $read[$i].ReadLineAsync()
                    if (-not $l.Trim()) { continue }
                    $any = $true
                    if ($l -match '^\s*progress:\s*(.*)$') { Show-Progress "  $($Matches[1])"; continue }
                    if ($l -match '^\s*log: (.*)$') { Write-Log $Matches[1]; continue }                    # for the log alone
                    $last = $l.Trim()
                    if ($OnLine) { & $OnLine $l } else { Say $l }
                }
            }
            if (-not $any -and $Doing) { Show-Progress ("  {0} ({1:N0} min)" -f $Doing, [Math]::Floor(((Get-Date) - $t0).TotalMinutes)) }
        }
        $p.WaitForExit()
        if ($p.ExitCode) { throw $(if ($last) { $last } else { "$(Split-Path -Leaf $Exe) ended with $($p.ExitCode)" }) }
    } finally { if (-not $p.HasExited) { try { $p.Kill() } catch {} } }
}

# One file from the internet, only with a known SHA-256: without the right one it never gets its name. HTTPS only.
function Save-File([string]$Url, [string]$Out, [string]$What, [string]$Sha256, [int]$Wait = 3) {
    if ($Sha256 -notmatch '^[0-9a-fA-F]{64}$') { throw "${What}: no hash is known for it, so it is not used" }
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $why = ""
    foreach ($try in 1..3) {
        try {
            $req = [Net.HttpWebRequest]::Create($Url); $req.UserAgent = "port-setup"; if ($req.Proxy) { $req.Proxy.Credentials = [Net.CredentialCache]::DefaultCredentials }; $req.Timeout = 60000; $req.ReadWriteTimeout = 60000
            $resp = $req.GetResponse()
            try {
                if ($resp.ResponseUri.Scheme -ne "https" -and $resp.ResponseUri.Host -ne "127.0.0.1") { throw "the address leads to one without a safe connection" }
                $in = $resp.GetResponseStream(); $fs = [IO.File]::Create("$Out.part"); $buf = New-Object byte[] 1048576; $n = 0L
                try {
                    while (($r = $in.Read($buf, 0, $buf.Length)) -gt 0) { $fs.Write($buf, 0, $r); $n += $r; Show-Progress ("  {0}: {1:N0} MB" -f $What, ($n / 1MB)) }
                } finally { $fs.Close() }
            } finally { $resp.Close() }
            if ((Get-FileSha "$Out.part") -eq $Sha256) {
                Move-Over "$Out.part" $Out
                return
            }
            $why = "what arrived does not have the hash this port knows, so it is not used"
        } catch { $why = $_.Exception.GetBaseException().Message }
        if ([IO.File]::Exists("$Out.part")) { [IO.File]::Delete("$Out.part") }
        Write-Log "${What}: $why (try $try)"
        if ($try -lt 3) { Start-Sleep -Seconds ($Wait * $try) }
    }
    throw "$What could not be downloaded: $why"
}

# The proxy that Windows uses for this address, when it comes from a script of the network (Python reads only one that is typed in)
function Get-SystemProxy([string]$Url) {
    try {
        $u = [Uri]$Url; $w = [Net.WebRequest]::GetSystemWebProxy()
        if ($w.IsBypassed($u)) { return "" }
        $p = $w.GetProxy($u); if ($p -and $p -ne $u) { $p.AbsoluteUri.TrimEnd("/") } else { "" }
    } catch { "" }
}
# Smart App Control lets no program start that nobody else in the world has: what is compiled on this PC is one. Only read here.
function Test-SmartAppControl {
    try { (Get-ItemProperty -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Control\CI\Policy" -Name VerifiedAndReputablePolicyState -ErrorAction Stop).VerifiedAndReputablePolicyState -eq 1 } catch { $false }
}

# ---------------------------------------------------------------- this port's tools

function Get-Config([string]$Root) {
    $f = Join-Path $Root "config.local.json"
    if (-not [IO.File]::Exists($f)) { return New-Object PSObject }
    try { [IO.File]::ReadAllText($f) | ConvertFrom-Json } catch { Stop-Start "This file is not valid JSON: $f", $_.Exception.Message }
}
function Set-Config([string]$Root, [string]$Key, [string]$Value) {
    $c = Get-Config $Root
    if ([string]$c.$Key -eq $Value) { return }
    $c | Add-Member -NotePropertyName $Key -NotePropertyValue $Value -Force
    [IO.File]::WriteAllText((Join-Path $Root "config.local.json"), ($c | ConvertTo-Json))     # (UTF-8 without a BOM, as Python wants it)
}

# What the download brings along finished: the engine, the small compiler for the game's library, and Python (ready\, tools\make_ready.py).
# -> what is wrong with it: "" nothing, "none" it is not there at all (the source code alone), or the files that are missing or cut short
function Get-ReadyFaults([string]$Root) {
    $dir = Join-Path $Root "ready"; $list = Join-Path $dir "files.json"
    if (-not [IO.File]::Exists($list)) { if ([IO.File]::Exists((Join-Path $dir "engine\InfamousRecomp.exe"))) { return "files.json" } else { return "none" } }
    $all = ([IO.File]::ReadAllText($list) | ConvertFrom-Json).files
    foreach ($f in $all.PSObject.Properties) {
        $i = New-Object IO.FileInfo (Join-Path $dir $f.Name.Replace("/", "\"))
        if (-not $i.Exists -or $i.Length -ne $f.Value[0]) { $f.Name.Replace("/", "\") }
    }
}

# The Python for the port's scripts: PORT_PYTHON, config.local.json, the one that the download brings along, or tools-cache\python. One that is
# only somewhere on this PC is not used, so that every build has the same.
function Get-PortPython([string]$Root) {
    foreach ($p in $env:PORT_PYTHON, [string](Get-Config $Root).python, (Join-Path $Root "ready\python\python.exe")) { if ($p -and [IO.File]::Exists($p)) { return $p } }
    $dir = Join-Path $Root "tools-cache\python"
    if ([IO.File]::Exists((Join-Path $dir ".ready")) -and [IO.File]::Exists((Join-Path $dir "python.exe"))) { return Join-Path $dir "python.exe" }
    ""
}
function Install-Python([string]$Root) {                          # (downloaded only for -FromSource)
    $py = Get-PortPython $Root
    if ($py) { return $py }
    $cache = Join-Path $Root "tools-cache"; $dir = Join-Path $cache "python"
    $file = "cpython-3.12.16+20261026-x86_64-pc-windows-msvc-install_only.tar.gz"; $tgz = Join-Path $cache $file
    [void][IO.Directory]::CreateDirectory($cache)
    Save-File "https://github.com/astral-sh/python-build-standalone/releases/download/20261026/$($file.Replace('+', '%2B'))" $tgz `
        "Python 3.12" "590dfcbe3a34c07301e6332e13e2188b98655cd072b08afa45a7998dc4c22bc5"
    $tar = Join-Path $env:SystemRoot "System32\tar.exe"
    if (-not [IO.File]::Exists($tar)) { throw "Windows' tar.exe is missing (it comes with Windows 10 version 1803 and newer)" }
    if ([IO.Directory]::Exists($dir)) { [IO.Directory]::Delete($dir, $true) }
    Invoke-Tool $tar @("-xzf", $tgz, "-C", $cache) "unpacking Python"                     # the archive's top folder is python\
    if (-not [IO.File]::Exists((Join-Path $dir "python.exe"))) { throw "unpacking Python failed" }
    [IO.File]::WriteAllText((Join-Path $dir ".ready"), "CPython 3.12.16`n")
    [IO.File]::Delete($tgz)
    Join-Path $dir "python.exe"
}
# Is Microsoft's C++ part still missing? (tools\fetch_tools.py looks again, more closely)
function Test-NeedsMsvc([string]$Root) {
    $c = Get-Config $Root
    if ($env:PORT_VCVARS -or $c.vcvars -or ($c.msvc -and $c.sdk)) { return $false }
    $t = Join-Path $Root "tools-cache"
    if (-not (".ready", "VC\Tools\MSVC" | Where-Object { -not (Test-Path -LiteralPath (Join-Path "$t\msvc" $_)) }) -and
        -not (".ready", "Include", "Lib", "bin" | Where-Object { -not (Test-Path -LiteralPath (Join-Path "$t\sdk" $_)) })) { return $false }
    $true
}
# v0.1.0 downloaded what compiles an engine into the port's folder. Nothing uses that any more. Only the folders that Setup made
# itself (.ready is its mark) and that config.local.json does not name. -> the bytes that are free again
function Remove-OldTools([string]$Root) {
    $c = Get-Config $Root; $named = @("deps", "llvm", "cmake", "ninja", "msvc", "sdk", "vcvars", "dlss", "fidelityfx" | ForEach-Object { [string]$c.$_ } | Where-Object { $_ })
    $was = Get-FreeBytes $Root
    if (-not $named.Count) {
        $cache = Join-Path $Root "tools-cache"
        foreach ($d in "llvm", "cmake", "ninja", "msvc", "sdk", "python") {
            $at = Join-Path $cache $d
            if ([IO.File]::Exists((Join-Path $at ".ready")) -and -not (Test-Junction $at)) { try { [IO.Directory]::Delete($at, $true) } catch { Write-Log "$at stays: $($_.Exception.GetBaseException().Message)" } }
        }
        $at = Join-Path $Root "deps"
        if ([IO.Directory]::Exists((Join-Path $at "glslang-src")) -and [IO.Directory]::Exists((Join-Path $at "Vulkan-Headers")) -and -not (Test-Junction $at)) { try { [IO.Directory]::Delete($at, $true) } catch { Write-Log "$at stays: $($_.Exception.GetBaseException().Message)" } }
        # and what compiling the engine left beside it
        $at = Join-Path $Root "work\port\build"
        foreach ($d in "CMakeFiles", "ps3recomp_sdk", "engine_include") { try { if ([IO.Directory]::Exists((Join-Path $at $d))) { [IO.Directory]::Delete((Join-Path $at $d), $true) } } catch {} }
        foreach ($f in "CMakeCache.txt", "build.ninja", ".ninja_deps", ".ninja_log", "cmake_install.cmake", "InfamousRecomp.pdb", "InfamousRecomp.lib", "ppu_hle_nids.cpp", "msvc.txt") { try { [IO.File]::Delete((Join-Path $at $f)) } catch {} }
    }
    [Math]::Max([long]0, (Get-FreeBytes $Root) - $was)
}

# ---------------------------------------------------------------- the player's game

# PARAM.SFO -> its texts and numbers
function Read-Sfo([string]$Path) {
    $b = [IO.File]::ReadAllBytes($Path)
    if ($b.Length -lt 20 -or [BitConverter]::ToUInt32($b, 0) -ne 0x46535000) { throw "$Path is not a PARAM.SFO" }
    $keys = [BitConverter]::ToUInt32($b, 8); $data = [BitConverter]::ToUInt32($b, 12); $out = @{}
    for ($i = 0; $i -lt [BitConverter]::ToUInt32($b, 16); $i++) {
        $e = 20 + 16 * $i
        $k = $keys + [BitConverter]::ToUInt16($b, $e); $n = [Array]::IndexOf($b, [byte]0, [int]$k)
        $at = $data + [BitConverter]::ToUInt32($b, $e + 12)
        $out[[Text.Encoding]::ASCII.GetString($b, $k, $n - $k)] = if ([BitConverter]::ToUInt16($b, $e + 2) -eq 0x0404) { [BitConverter]::ToUInt32($b, $at) }
            else { [Text.Encoding]::UTF8.GetString($b, $at, [BitConverter]::ToUInt32($b, $e + 4)).TrimEnd([char]0) }
    }
    $out
}

# tools\game_copy.py: what it says of a copy, or does with it. "why" in the answer: the copy cannot be used, "code" is the exit code for that
function Invoke-GameCopy([string]$Python, [string]$Tools, [string[]]$Arguments, [string]$Doing) {
    $script:seen = "{}"
    Invoke-Tool $Python (@("-I", (Join-Path $Tools "game_copy.py")) + $Arguments) $Doing { param($l) if ($l.StartsWith("{")) { $script:seen = $l; Write-Log $l } else { Say $l } }
    $script:seen | ConvertFrom-Json
}
# The RPCS3s of this PC as it takes them: the one that is known, and the consoles' hard disks
function Get-CopyPlaces([string]$Rpcs3) { if ($Rpcs3) { "--rpcs3"; $Rpcs3; Get-Rpcs3Folders $Rpcs3 "dev_hdd0" | ForEach-Object { "--hdd"; $_ } } }

# The RPCS3 folder, if there is one: the one that is set, or the one the game lies in
function Find-Rpcs3([string]$Known, [string]$Game) {
    if ($Known -and $Known -match '\.exe$') { $Known = Split-Path -Parent $Known }
    if ($Known -and [IO.File]::Exists((Join-Path $Known "rpcs3.exe"))) { return $Known.TrimEnd('\') }
    for ($d = $Game; $d; $d = Split-Path -Parent $d) { if ([IO.File]::Exists((Join-Path $d "rpcs3.exe"))) { return $d } }
    ""
}

# Every file in $From\$Sub (not through links), its name from $From on; $Last comes last: the file that says that all is there
function Get-Files([string]$From, [string]$Sub, [string]$Last) {
    $From = $From.TrimEnd('\') + "\"; $end = $null
    $todo = New-Object System.Collections.Queue; $todo.Enqueue((New-Object IO.DirectoryInfo ($From + $Sub)))
    while ($todo.Count) {
        foreach ($e in $todo.Dequeue().GetFileSystemInfos()) {
            if (Test-Link $e) { continue }
            if ($e -is [IO.DirectoryInfo]) { $todo.Enqueue($e); continue }
            $o = [pscustomobject]@{ Name = $e.FullName.Substring($From.Length); File = $e }
            if ($o.Name -eq $Last) { $end = $o } else { $o }
        }
    }
    $end
}
# What of a copy is copied: PS3_GAME and the disc's mark. (The console update on some copies is not needed.) One from the PlayStation Store
# has its title ID for a name, and is what a disc has as PS3_GAME.
function Get-GameFiles([string]$From, [string]$Kind = "disc") {
    if ($Kind -eq "store") { Get-Files $From "" "PARAM.SFO" | Where-Object { $_ } | ForEach-Object { $_.Name = "PS3_GAME\$($_.Name)"; $_ }; return }
    $sfb = New-Object IO.FileInfo (Join-Path $From "PS3_DISC.SFB")
    if ($sfb.Exists) { [pscustomobject]@{ Name = "PS3_DISC.SFB"; File = $sfb } }
    Get-Files $From "PS3_GAME" "PS3_GAME\PARAM.SFO"
}
# (a FAT drive keeps times to 2 seconds)
function Test-Copied($Item, [string]$To) {
    $t = New-Object IO.FileInfo (Join-Path $To $Item.Name)
    $t.Exists -and $t.Length -eq $Item.File.Length -and [Math]::Abs(($t.LastWriteTimeUtc - $Item.File.LastWriteTimeUtc).TotalSeconds) -le 2
}
# Copies what is not there yet; a file gets its name when it is whole, so a copy that was broken off goes on where it stopped
function Copy-Files($Items, [string]$To, [string]$What) {
    $left = @($Items | Where-Object { -not (Test-Copied $_ $To) })
    $total = [long]($left | ForEach-Object { $_.File.Length } | Measure-Object -Sum).Sum; $done = 0L
    if (-not $left.Count) { return }
    $long = $left | Sort-Object { $_.Name.Length } | Select-Object -Last 1
    if ((Join-Path $To $long.Name).Length -gt 250) { Stop-Start "The port's folder has a name that is too long for the game's files.", "Move it to a shorter one, for example C:\Games\inFAMOUS" }
    Say ("  copying {0}: {1:N1} GB" -f $What, ($total / 1GB))
    $buf = New-Object byte[] 4194304
    foreach ($i in $left) {
        $t = Join-Path $To $i.Name; $part = "$t.part"
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent $t))
        $in = [IO.File]::Open($i.File.FullName, "Open", "Read", "Read")
        try {
            $out = [IO.File]::Create($part)
            try {
                while (($n = $in.Read($buf, 0, $buf.Length)) -gt 0) {
                    $out.Write($buf, 0, $n); $done += $n
                    Show-Progress ("  {0:N0} % ({1:N1} of {2:N1} GB)" -f (100 * $done / [Math]::Max([long]1, $total)), ($done / 1GB), ($total / 1GB))
                }
            } finally { $out.Close() }
        } finally { $in.Close() }
        [IO.File]::SetLastWriteTimeUtc($part, $i.File.LastWriteTimeUtc)
        Move-Over $part $t
    }
}

# ---------------------------------------------------------------- decrypting

# The system modules that the game runs as Sony wrote them, and their hashes in the version this port is tested with
$script:Firmware = [ordered]@{}
$script:FirmwareFile = [IO.File]::ReadAllText((Join-Path $PSScriptRoot "firmware.json")) | ConvertFrom-Json
foreach ($m in $script:FirmwareFile.modules.PSObject.Properties) { $script:Firmware[$m.Name] = $m.Value }
# those that are not there, or are of another version
function Get-MissingModules([string]$Root) { $script:Firmware.Keys | Where-Object { $f = Join-Path $Root "firmware\$_.prx"; -not [IO.File]::Exists($f) -or (Get-FileSha $f) -ne $script:Firmware[$_] } }

# A virus scanner holds a new file for a moment, and Windows then says "access denied" or "in use"
function Invoke-Patiently([scriptblock]$Do) {
    for ($i = 0; ; $i++) {
        try { & $Do; return }
        catch {
            $e = $_.Exception.GetBaseException()
            if ($i -ge 40 -or -not ($e -is [UnauthorizedAccessException] -or ($e -is [IO.IOException] -and ($e.HResult -band 0xFFFF) -in 5, 32, 33))) { throw }
            Start-Sleep -Milliseconds 500
        }
    }
}
# $From gets the name $To, whatever had it
function Move-Over([string]$From, [string]$To) {
    Invoke-Patiently {
        if ([IO.File]::Exists($To)) { [IO.File]::SetAttributes($To, [IO.FileAttributes]::Normal); [IO.File]::Delete($To) }
        [IO.File]::Move($From, $To)
    }
}

function Test-Elf([string]$Path) { [IO.File]::Exists($Path) -and (Read-Start $Path 4) -eq "7F454C46" }

# RPCS3 decrypts one program file with "--decrypt", written beside it: so it gets a copy in a folder of its own, and nothing is
# ever written where the player's files are
function Invoke-Rpcs3Decrypt([string]$Rpcs3, [string]$In, [string]$Out, [int]$Minutes = 5) {
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("port-decrypt-" + [guid]::NewGuid().ToString("N"))
    [void][IO.Directory]::CreateDirectory($tmp)
    try {
        $copy = Join-Path $tmp (Split-Path -Leaf $In)
        [IO.File]::Copy($In, $copy)
        [IO.File]::SetAttributes($copy, [IO.FileAttributes]::Normal)
        foreach ($mode in @("--headless", "--decrypt"), @("--decrypt")) {
            $psi = New-Object System.Diagnostics.ProcessStartInfo (Join-Path $Rpcs3 "rpcs3.exe")
            $psi.Arguments = (($mode + $copy) | ForEach-Object { ConvertTo-Argument $_ }) -join " "
            $psi.WorkingDirectory = $Rpcs3; $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
            $p = [System.Diagnostics.Process]::Start($psi)
            if (-not $p.WaitForExit($Minutes * 60000)) { try { $p.Kill() } catch {} }
            $got = @([IO.Directory]::GetFiles($tmp) | Where-Object { $_ -ne $copy -and (Test-Elf $_) })
            if ($got.Count) { [IO.File]::Copy($got[0], $Out, $true); return }
        }
        throw "RPCS3 did not decrypt $(Split-Path -Leaf $In)"
    } finally { try { [IO.Directory]::Delete($tmp, $true) } catch {} }
}
# An encrypted program file of the player's -> $Out. The port brings no keys and no decrypter: tools\sony_files.py gets one and runs
# it. When that does not work and the player has an RPCS3, that one does it. A file that is decrypted already is copied.
function Invoke-Decrypt([string]$In, [string]$Out, [string]$Python, [string]$Tools, [string]$Rpcs3 = "") {
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $Out))
    $part = "$Out.new"
    if ([IO.File]::Exists($part)) { [IO.File]::Delete($part) }
    if (Test-Elf $In) { [IO.File]::Copy($In, $part) }
    else {
        try { Invoke-Tool $Python @("-I", (Join-Path $Tools "sony_files.py"), "decrypt", $In, $part) "decrypting $(Split-Path -Leaf $In)" }
        catch {
            $why = $_.Exception.Message
            if (-not $Rpcs3) { throw }
            Write-Log "$why; now with RPCS3"
            try { Invoke-Rpcs3Decrypt $Rpcs3 $In $part } catch { throw "$why`r`n$($_.Exception.Message)" }
        }
    }
    [IO.File]::SetAttributes($part, [IO.FileAttributes]::Normal)
    Move-Over $part $Out
}

# ---------------------------------------------------------------- what the log says about this PC

# One fact a line; a question that Windows does not answer costs nothing but its line. No name of the user or the PC.
function Get-PcFacts([string]$Root) {
    $say = { param($What, $Get) $t = try { @(& $Get) -join "; " } catch { "" }; "${What}: $(if ($t) { $t } else { 'unknown' })" }
    & $say "port" {
        $v = try { [IO.File]::ReadAllLines((Join-Path $Root "port-version.txt"))[0] } catch { "a copy of the repository" }
        $n = [regex]::Match([IO.File]::ReadAllText((Join-Path $Root "port\CMakeLists.txt")), '(?m)^project\(\w+ VERSION ([\d.]+)').Groups[1].Value
        "$n ($v)"
    }
    & $say "Windows" { Get-CimInstance Win32_OperatingSystem -OperationTimeoutSec 5 | ForEach-Object { "$($_.Caption), $($_.Version), $($_.OSArchitecture), {0:N0} of {1:N0} GB memory free" -f ($_.FreePhysicalMemory / 1MB), ($_.TotalVisibleMemorySize / 1MB) } }
    & $say "processor" { "$((Get-ItemProperty -LiteralPath 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor\0').ProcessorNameString.Trim()), $([Environment]::ProcessorCount) threads" }
    & $say "graphics" { Get-CimInstance Win32_VideoController -OperationTimeoutSec 5 | ForEach-Object { "$($_.Name), driver $($_.DriverVersion)" } }
    & $say "drive of the port" { $d = New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($Root)); "$($d.DriveType), $($d.DriveFormat), {0:N0} of {1:N0} GB free" -f ($d.AvailableFreeSpace / 1GB), ($d.TotalSize / 1GB) }
    & $say "folder of the port" { "$($Root.Length) characters$(if ($Root -match '[^ -~]') { ', some not English' })$(if ($Root -match ' ') { ', with a space' })" }
    & $say "virus protection" { Get-CimInstance -Namespace root/SecurityCenter2 AntiVirusProduct -OperationTimeoutSec 5 | ForEach-Object { $_.displayName } }
    & $say "long paths" { if ((Get-ItemProperty -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Control\FileSystem").LongPathsEnabled) { "on" } else { "off" } }
}

# ---------------------------------------------------------------- space, and what is done already

function Get-FreeBytes([string]$Path) { (New-Object IO.DriveInfo ([IO.Path]::GetPathRoot([IO.Path]::GetFullPath($Path)))).AvailableFreeSpace }

# What Setup still writes, in bytes, name by name. $Copy: the game's bytes that are not copied yet.
function Get-SpaceNeeded([string]$Root, [string]$Id, [long]$Copy, [bool]$Installs = $false, [bool]$FromSource = $false) {
    $o = [ordered]@{ "the game's files" = $Copy }
    # (only a linked game on another drive is copied in part, engine/runtime/ppu/ppu_fs_install.h)
    if ($Installs -and -not [IO.File]::Exists((Join-Path $Root "game\dev_hdd0\game\$Id\USRDIR\ne.bv"))) { $o["what the game installs"] = [long]1.3GB }
    # Sony's file, and what is in it, until the three modules are out of it
    if (@(Get-MissingModules $Root).Count) { $o["the PS3's system software (deleted again)"] = [long]0.5GB }
    # LLVM: the archive (0.8 GB) and what is taken from it; Microsoft's parts; CMake; the libraries
    if ($FromSource -and -not [IO.File]::Exists((Join-Path $Root "tools-cache\llvm\.ready")) -and -not (Get-Config $Root).llvm) { $o["the build tools"] = [long]3GB }
    if (-not [IO.File]::Exists((Join-Path $Root "work\port\build\InfamousRecomp.exe"))) { $o["building the game"] = [long]2GB }
    $o
}

# Of NVIDIA's DLSS and AMD's FSR 3.1 (tools\upscalers.json) those that are not on this PC, as tools\fetch_tools.py sees it
function Get-MissingUpscalers([string]$Root) {
    $c = Get-Config $Root; $deps = if ($c.deps) { [string]$c.deps } else { Join-Path $Root "deps" }
    $all = [IO.File]::ReadAllText((Join-Path $PSScriptRoot "upscalers.json")) | ConvertFrom-Json
    foreach ($k in "dlss", "fidelityfx") {
        $p = $all.$k
        if ($c.$k) { continue }
        if (@($p.files | Where-Object { $f = Join-Path $deps "$($p.folder)\$($_.to)"; -not [IO.File]::Exists($f) -or (New-Object IO.FileInfo $f).Length -lt $_.size }).Count) { $p }
    }
}

# What was chosen and which steps of the translation are done, for a Setup that was broken off
function Read-State([string]$Root) {
    $s = @{ game = ""; key = ""; copying = ""; license = $false; upscalers = ""; link = $false; cloud = $false; stamp = ""; built = @() }
    try { $j = [IO.File]::ReadAllText((Join-Path $Root "work\setup.json")) | ConvertFrom-Json; foreach ($k in @($s.Keys)) { if ($null -ne $j.$k) { $s[$k] = $j.$k } } } catch {}
    $s.built = @($s.built)
    $s
}
function Save-State([string]$Root, [hashtable]$State) {
    [void][IO.Directory]::CreateDirectory((Join-Path $Root "work"))
    $f = Join-Path $Root "work\setup.json"
    Invoke-Patiently { [IO.File]::WriteAllText("$f.part", ($State | ConvertTo-Json)) }
    Move-Over "$f.part" $f
}
# One hash over what the translation is made from: another version of the port, or of the game's program, translates anew
function Get-TranslationStamp([string]$Root) {
    $files = @(foreach ($d in @("engine\tools", "*.py"), @("port\tools", "*.py"), @("titles", "*"), @("natives\spu", "*.c"), @("firmware", "*.prx"), @("eboot", "EBOOT.elf"), @("tools", "rebuild.py")) {
        $p = Join-Path $Root $d[0]; if ([IO.Directory]::Exists($p)) { [IO.Directory]::GetFiles($p, $d[1]) | Where-Object { $_ -notlike "*.heat.txt" } } })   # (that list moves compiled code, it translates nothing)
    if ([IO.File]::Exists((Join-Path $Root "work\edition\title.json"))) { $files += @("title.json", "hooks.txt" | ForEach-Object { Join-Path $Root "work\edition\$_" } | Where-Object { [IO.File]::Exists($_) }) }      # another edition's
    $list = ($files | Sort-Object | ForEach-Object { "$($_.Substring($Root.Length)) $(Get-FileSha $_)" }) -join "`n"
    -join ([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($list)) | ForEach-Object { $_.ToString("x2") })
}

# How many files are compiled at once: every core but one, and 1.5 GB of memory for each
function Get-BuildJobs([int]$Cores, [double]$MemoryGB) { [int][Math]::Max(1, [Math]::Min($Cores - 1, [Math]::Floor($MemoryGB / 1.5))) }
