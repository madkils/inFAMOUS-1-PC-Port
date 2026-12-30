# Builds the game from the player's own copy of it ("Setup.cmd"). Questions come first, then it works alone. It can be closed
# at any time: the next start goes on where it stopped.
#   1. this PC, the game (which copy is it, whole and decrypted? tools\game_copy.py), the free space
#   2. the game's files into game\ (5.7 GB, copied or unpacked, never moved)
#   3. the game's program (tools\game_copy.py: does the port work with it?) and three modules of the PS3's system software, decrypted
#      (tools\sony_files.py; the system software comes from Sony's own servers, or from the folder "Sony files" when the player has put it there)
#   4. the engine: finished, it came with the download (ready\, tools\make_ready.py), and so did Python and the small compiler of step 5
#   5. the game translated and compiled on this PC (tools\rebuild.py), then its shaders made for this PC's graphics card
#      (tools\start_game.ps1 -PrepareShaders)
# Nothing is installed, and no build tools are downloaded. Only -FromSource does that, for who works on the engine itself.
# The game, the key of its disc and its license are the player's own. Neither they nor keys or system software are in this repository.
# An RPCS3 is not needed. When there is one, its copy of the game, its system software and what the game has installed in it are
# used, and it can stand in when ps3tool fails.
#   -Game <folder or file>  the folder with PS3_GAME in it, the drive of an opened disc image, a disc image (.iso), or a copy from the
#                           PlayStation Store: its folder (dev_hdd0\game\<title ID>) or its .pkg
#   -DiscKey <file>         the key of an encrypted disc image (.dkey, .key or .ird), or the license of a copy from the PlayStation Store
#                           (.rap); found by itself beside the game, a license in an RPCS3 too
#   -Rpcs3 <folder>         the folder with rpcs3.exe, if one is to be used
#   -LinkGame               do not copy the game: game\disc becomes a link to it, and it must stay where it is
#   -CheckOnly              only step 1
#   -Answer yes|no          the answer to the questions, for whoever starts this without a keyboard (not to a license)
#   -NoShaders              do not make the shaders; the game's first start does it at its title screen
#   -FromSource             compile the engine here, too, from the sources in this folder. That needs build tools (tools\fetch_tools.py downloads
#                           them with known hashes, 1.6 GB), libraries, and C++ files of Microsoft under their license
#       -AcceptMsvcLicense      yes to that license (asked otherwise)
#       -Upscalers yes|no       also NVIDIA's DLSS and AMD's FSR 3.1 from their makers, under the makers' licenses (asked otherwise);
#                               dlss or fidelityfx: only this one of the two
#   -Force                  also on a PC where the port is tested ("lock" in config.local.json), and in a folder or on a PC where
#                           Setup would rather stop (a network drive, OneDrive, Smart App Control)
param(
    [string]$Game = "",
    [string]$DiscKey = "",
    [string]$Rpcs3 = "",
    [switch]$AcceptMsvcLicense,
    [ValidateSet("", "yes", "no", "dlss", "fidelityfx")][string]$Upscalers = "",
    [switch]$LinkGame,
    [switch]$CheckOnly,
    [ValidateSet("", "yes", "no")][string]$Answer = "",
    [switch]$NoShaders,
    [switch]$FromSource,
    [switch]$Force
)
$ErrorActionPreference = "Stop"
# Under AppLocker or App Control Windows gives scripts a small language without .NET: the first error would say so in riddles
if ($ExecutionContext.SessionState.LanguageMode -ne "FullLanguage") {
    Write-Host "The administrator of this PC lets no script work here (AppLocker or App Control: PowerShell runs in $($ExecutionContext.SessionState.LanguageMode)). The port can only be used on this PC when they allow it."
    exit 1
}
$root = Split-Path -Parent $PSScriptRoot
# An update that was cut off has left files of two versions here: the one from before comes back, and this script begins again. (69: the
# update is at work, and it is the one that calls here)
if ([IO.File]::Exists((Join-Path $root "work\update\before\going.txt"))) {
    $back = 1
    try { & (Join-Path $root "work\update\before\update_port.ps1") -Root $root -Undo; $back = $LASTEXITCODE } catch { Write-Host $_.Exception.Message }
    if (-not $back) { & $PSCommandPath @PSBoundParameters; exit $LASTEXITCODE }
    if ($back -ne 69) {
        $global:PortStop = 79; $global:PortStopText = "An update was cut off, and the version from before it could not be put back. Is the drive full? Make room, then start again."
        Write-Host $global:PortStopText
        exit 79
    }
}
foreach ($f in "player_text.ps1", "safe_paths.ps1", "player_saves.ps1", "setup_lib.ps1") {
    if (-not [IO.File]::Exists((Join-Path $PSScriptRoot $f))) { Write-Host "A part of the port is missing: $(Join-Path $PSScriptRoot $f)"; exit 1 }
}
. (Join-Path $PSScriptRoot "setup_lib.ps1")
$license = "https://go.microsoft.com/fwlink/?LinkId=2179911"

function Step([int]$N, [string]$Text) { Say ""; Say "[$N/5] $Text" }

# A folder, or with $Files (a filter) a file, from Windows' own window; "" when none was chosen or nobody is there to choose
function Read-Path([string]$Text, [string]$Files = "") {
    try {
        if ($Answer -or [Console]::IsInputRedirected -or -not [Environment]::UserInteractive) { return "" }
        Say "  $Text (a window opens for it)"
        Add-Type -AssemblyName System.Windows.Forms
        $front = New-Object System.Windows.Forms.Form -Property @{ TopMost = $true; ShowInTaskbar = $false }
        if ($Files) {
            $d = New-Object System.Windows.Forms.OpenFileDialog -Property @{ Title = $Text; Filter = $Files }
            if ($d.ShowDialog($front) -eq "OK") { return $d.FileName }
        } else {
            $d = New-Object System.Windows.Forms.FolderBrowserDialog -Property @{ Description = $Text; ShowNewFolderButton = $false }
            if ($d.ShowDialog($front) -eq "OK") { return $d.SelectedPath }
        }
    } catch { Write-Log "the window to choose: $($_.Exception.Message)" }
    ""
}

# Everything that is run from here on works under a name that the tools take, and Python is what all of them need first
function Start-Tools {
    if ($script:py) { return }
    $script:b = Get-BuildRoot $root
    if ($script:b -ne $root) { Say "  the tools work in $($script:b), a link to this folder (they do not take its name)" }
    $script:tools = Join-Path $script:b "tools"
    $script:py = Install-Python $script:b
    $proxy = if ($env:HTTPS_PROXY) { "" } else { Get-SystemProxy "https://github.com/" }
    if ($proxy) { Write-Log "proxy: $proxy"; $env:HTTPS_PROXY = $proxy; $env:HTTP_PROXY = $proxy }      # (only for what Setup starts)
}

# What the copy in $Path is (tools\game_copy.py, look). $Rap: the license that was given for it
function Read-Copy([string]$Path, [string]$Rap = "") {
    Start-Tools
    Invoke-GameCopy $script:py $script:tools (@("look", $Path) + @(if ($Rap) { "--rap", $Rap }) + @(Get-CopyPlaces $rp)) "looking at your copy of the game"
}
function Get-Copy([string]$Path, [string]$Rap = "") {
    $a = Read-Copy $Path.Trim().Trim('"') $Rap
    if ($a.why) { Stop-Start $a.why, "What was chosen: $Path" -Code $a.code }
    $a
}

# -> the copy that the player chooses
function Select-Game([hashtable]$State) {
    if ($Game) { return Get-Copy $Game $DiscKey }
    if ($State.game -and (Test-Path -LiteralPath $State.game)) { Say "  going on with the game in $($State.game)"; return Get-Copy $State.game $(if ($DiscKey) { $DiscKey } else { $State.key }) }
    if ($rp) {
        Start-Tools
        foreach ($c in @((Invoke-GameCopy $script:py $script:tools (@("find") + @(Get-CopyPlaces $rp)) "looking for the game in RPCS3").copies)) {
            Say "  RPCS3 has the game: $($c.name), $($c.path)"
            if (Read-YesNo "  Use this copy?" $Answer) { return $c }
        }
    }
    $g = if (-not $Answer -and (Read-YesNo "  Is your copy of the game one file, an .iso or a .pkg? (No: a folder)")) {
        Read-Path "Choose your inFAMOUS for the PS3: a disc image or a package from the PlayStation Store" "Disc images and packages (*.iso;*.pkg)|*.iso;*.pkg|All files|*.*"
    } else { Read-Path "Choose your inFAMOUS for the PS3: the folder that holds PS3_GAME, or the folder of a copy from the PlayStation Store" }
    if ($g) { return Get-Copy $g $DiscKey }
    Stop-Start "No game was chosen.", "Needed is your own copy of inFAMOUS for the PS3, from any region: its folder, decrypted, a disc image (.iso), or a copy from the PlayStation Store.",
               "Start Setup again and choose it, or: Setup.cmd -Game <folder, .iso or .pkg>" -Code 71
}

# The key of an encrypted disc image, or the license of a copy from the PlayStation Store: $About.key
function Add-Key($About, [hashtable]$State) {
    if ($About.encrypted) {
        if ($DiscKey) {
            if (-not [IO.File]::Exists($DiscKey)) { Stop-Start "There is no file $DiscKey" -Code 84 }
            $About.key = [IO.Path]::GetFullPath($DiscKey)
        } elseif (-not $About.key -and $State.game -eq $About.path -and [IO.File]::Exists($State.key)) { $About.key = $State.key }
        if (-not $About.key) {
            Say "  this disc image is encrypted: its key is needed, a .dkey or .ird file"
            $About.key = Read-Path "Choose the key of this disc" "Disc keys (*.dkey;*.key;*.ird)|*.dkey;*.key;*.ird|All files|*.*"
        }
        if (-not $About.key) {
            Stop-Start "This disc image is encrypted, and its key is not there. The port has no keys.",
                       "Put the key of your disc beside the image, with the same name: $([IO.Path]::GetFileNameWithoutExtension($About.path)).dkey or .ird",
                       "or: Setup.cmd -Game <.iso> -DiscKey <file>" -Code 84
        }
    } elseif ($About.license -and (Get-Title $root).title_id -ne $About.title_id) {          # (else its program is open already)
        if (-not $About.rap) {
            Say "  this copy is from the PlayStation Store: your license for it is needed, $($About.license).rap"
            $f = Read-Path "Choose your license for this copy, $($About.license).rap" "Licenses (*.rap)|*.rap|All files|*.*"
            if ($f) { $About.rap = (Get-Copy $About.path $f).rap }
        }
        if (-not $About.rap) {
            Stop-Start "This copy is from the PlayStation Store: its program opens only with your own license for it, the file $($About.license).rap. The port has no licenses.",
                       "Put it beside the game. An RPCS3 that plays this copy has it in dev_hdd0\home\00000001\exdata.", "or: Setup.cmd -Game <folder or .pkg> -DiscKey <the .rap file>" -Code 84
        }
        $About.key = $About.rap
    }
}

# The program of the copy in this folder (what a disc has as PS3_GAME), decrypted, when the port works with it
function Get-Program([string]$Ps3Game, $Title, [hashtable]$State, [string]$Near) {
    $elf = Join-Path $root "eboot\EBOOT.elf"; $right = $Title.eboot_elf_sha256
    Start-Tools
    if ((Read-Sfo (Join-Path $Ps3Game "PARAM.SFO")).TITLE_ID -eq $Title.title_id) {       # perhaps the program the port was written with: its hash says it, the title ID does not
        $have = (Test-Elf $elf) -and (Get-FileSha $elf) -eq $right
        if (-not $have) {
            $usr = Join-Path $Ps3Game "USRDIR"; $new = "$elf.us"
            $ready = @((Join-Path $usr "EBOOT.elf"), (Join-Path $usr "EBOOT.BIN") | Where-Object { (Test-Elf $_) -and (Get-FileSha $_) -eq $right })
            try { Invoke-Decrypt $(if ($ready.Count) { $ready[0] } else { Join-Path $usr "EBOOT.BIN" }) $new $script:py $script:tools $rp } catch { Stop-Start "The game's program could not be decrypted.", $_.Exception.Message }
            $have = (Get-FileSha $new) -eq $right
            if ($have) { Move-Over $new $elf } else { [IO.File]::Delete($new) }            # (another version of it, or a changed one)
        }
        if ($have) { foreach ($f in $edition, (Join-Path $root "work\edition\copy.json")) { if ([IO.File]::Exists($f)) { [IO.File]::Delete($f) } }; return }
    }
    $a = Invoke-GameCopy $script:py $script:tools (@("program", $Ps3Game, "--beside", $Near) + @(if ($State.key -like "*.rap") { "--rap", $State.key }) + @(Get-CopyPlaces $rp)) "looking at the game's program"
    if ($a.why) { Stop-Start $a.why -Code $a.code }
}

$script:py = ""; $script:b = ""; $script:tools = ""
$status = 0
try {
    if (-not [Environment]::Is64BitOperatingSystem -or [Environment]::OSVersion.Version.Build -lt 17134) { Stop-Start "The port needs 64-bit Windows 10 (version 1803 or newer) or Windows 11." -Code 77 }
    $why = Test-PortFolder $root
    if ($why -and -not $Force) { Stop-Start $why -Code 78 }
    try {
        $logs = Join-Path $root "work\logs"
        [void][IO.Directory]::CreateDirectory($logs)
        if ([IO.File]::Exists("$logs\setup.log")) { [IO.File]::Copy("$logs\setup.log", "$logs\setup-before.log", $true) }     # (the one with the fault, when Setup is started again)
        $script:log = New-Object IO.StreamWriter((Join-Path $root "work\logs\setup.log"), $false, (New-Object Text.UTF8Encoding $false))
    } catch {
        Stop-Start "Setup cannot write into $root", $_.Exception.GetBaseException().Message, "Move the port to a folder of your own (not Program Files), and run Setup only once at a time." `
                   -Code $(if (($_.Exception.GetBaseException().HResult -band 0xFFFF) -eq 32) { 69 } else { 78 })       # (32: another one has the log open)
    }
    $script:log.AutoFlush = $true
    Write-Log "$(Get-Date -Format s) $root, Windows $([Environment]::OSVersion.Version), PowerShell $($PSVersionTable.PSVersion)"
    Get-PcFacts $root | ForEach-Object { Write-Log "  $_" }
    if ($PSBoundParameters.Count) { Write-Log "  started with: -$(@($PSBoundParameters.Keys) -join ' -')" }
    $title = [IO.File]::ReadAllText((Join-Path $root "titles\BCUS98119.json")) | ConvertFrom-Json      # the American disc's; another's is $edition, for the build (tools\edition.py)
    $edition = Join-Path $root "work\edition\title.json"
    $config = Get-Config $root
    # What the download brings along finished. Without it only somebody who works on the port goes on (-FromSource)
    $bad = @(if (-not $FromSource) { Get-ReadyFaults $root })
    if ($bad -contains "none") {
        Stop-Start "This folder has only the port's source code, not the finished port.", "Take the download for Windows, its name ends in Windows-x64.zip: https://github.com/madkils/inFAMOUS-1-PC-Port/releases",
                   "Unpack all of it into this folder or a new one, then start again." -Code 70
    } elseif ($bad.Count) {
        Stop-Start "$(if ($bad.Count -eq 1) { "A part of the port is" } else { "$($bad.Count) parts of the port are" }) missing or not whole: ready\$(@($bad | Select-Object -First 3) -join ', ready\')$(if ($bad.Count -gt 3) { ' ...' })",
                   "Unpack the whole download into this folder again. When a part goes missing again, an antivirus program takes it away: let it leave this folder alone." -Code 83
    }
    if ($config.lock -and -not $Force) { Stop-Start "This PC tests the port (config.local.json has `"lock`"): build with tools\rebuild.py behind the lock, or give -Force." }
    $exe = Join-Path $root "work\port\build\InfamousRecomp.exe"
    if ([IO.File]::Exists($exe)) { try { [IO.File]::Open($exe, "Open", "ReadWrite", "None").Close() } catch [IO.IOException] { Stop-Start "The game is running. Close it, then start Setup again." -Code 69 } }

    Step 1 "Looking at this PC and your game"
    $state = Read-State $root
    if (-not $Force -and (Test-SmartAppControl)) {
        Say "  Smart App Control is on on this PC (Windows Security, App & browser control). It lets only programs start that are known"
        Say "  in the world, and the game is compiled here, on this PC: Windows will most likely not start it."
        if (-not (Read-YesNo "  Build it all the same?" $Answer)) { Stop-Start "Nothing was built.", "The port does not go together with Smart App Control. Whether this PC keeps it is your decision." -Code 77 }
    }
    $cloud = Get-CloudFolder $root
    if ($cloud -and -not $Force -and -not $state.cloud) {
        Say "  The port's folder lies in OneDrive: $cloud"
        Say "  OneDrive would upload about 15 GB, and it holds or takes away files while they are used."
        if (-not (Read-YesNo "  Go on here all the same?" $Answer)) { Stop-Start "Move the port's folder out of OneDrive, for example to C:\Games\inFAMOUS, and start Setup there." -Code 78 }
        $state.cloud = $true
    }
    if ($Rpcs3 -and -not (Find-Rpcs3 $Rpcs3 "")) { Stop-Start "There is no rpcs3.exe in $Rpcs3" }
    $rp = Find-Rpcs3 $(if ($Rpcs3) { $Rpcs3 } else { [string]$config.rpcs3 }) ""
    $disc = Join-Path $root "game\disc"
    # the copy from before counts when nothing else was chosen now
    $own = $null
    if (-not $Game -and [IO.File]::Exists((Join-Path $disc "PS3_GAME\PARAM.SFO"))) {
        $own = Read-Copy $disc $(@($DiscKey, $state.key | Where-Object { $_ -like "*.rap" -and [IO.File]::Exists($_) })[0])
        if ($own.why) { Write-Log "the copy in ${disc}: $($own.why)"; $own = $null }
    }
    $about = if ($own) { $own } else { Select-Game $state }
    $from = $about.path; $folder = $about.kind -in "disc", "store"
    if ($from.TrimEnd('\') -eq $disc) { $own = $about }
    if ($LinkGame -and -not $own -and $about.kind -ne "disc") {
        Stop-Start "-LinkGame is for a copy of the disc in a folder. $(if ($about.kind -eq "image") { "A disc image is unpacked into the port's folder." } else { "One from the PlayStation Store goes into the port's folder." })"
    }
    Add-Key $about $state
    # another copy that is there stays: it may be the only one the player has
    $there = Join-Path $disc "PS3_GAME\PARAM.SFO"
    if (-not $own -and [IO.File]::Exists($there) -and -not (Test-Junction $disc) -and ($sfo = Read-Sfo $there).TITLE_ID -ne $about.title_id) {
        Stop-Start "$disc holds another copy of the game ($($sfo.TITLE_ID)).", "Move that folder away, or delete it when you do not need it, then start Setup again." -Code 72
    }
    Say "  $($about.name): $from"
    if (-not $rp) { $rp = Find-Rpcs3 "" $from }

    # what is still encrypted
    if (@(Get-MissingModules $root).Count) {
        $fw = $script:FirmwareFile
        Say ("  the PS3's system software $($fw.version) ({0:N0} MB) comes from Sony, or from the folder `"Sony files`" if you have put $($fw.file) there" -f ($fw.bytes / 1MB))
    }
    if ($rp) { Say "  there is an RPCS3 too, what it has can be used: $rp" }

    $link = -not $own -and $about.kind -eq "disc" -and ($LinkGame -or $state.link)
    $files = @(if (-not $own -and -not $link -and $folder) { Get-GameFiles $from $about.kind | Where-Object { -not (Test-Copied $_ $disc) } })
    $copy = [long]($files | ForEach-Object { $_.File.Length } | Measure-Object -Sum).Sum
    if (-not $folder) {                                # (what is unpacked already counts; ps3tool begins anew)
        $copy = [long]$about.bytes
        if ($about.kind -eq "image" -and -not $about.encrypted -and [IO.Directory]::Exists((Join-Path $disc "PS3_GAME"))) { $copy = [Math]::Max([long]0, $copy - [long](Get-Files $disc "PS3_GAME" "" | ForEach-Object { $_.File.Length } | Measure-Object -Sum).Sum) }
    }
    $need = Get-SpaceNeeded $root $about.title_id $copy ($link -and [IO.Path]::GetPathRoot($from) -ne [IO.Path]::GetPathRoot($root)) ([bool]$FromSource)
    $sum = [long]($need.Values | Measure-Object -Sum).Sum; $free = Get-FreeBytes $root
    foreach ($k in $need.Keys) { if ($need[$k]) { Say ("  {0,6:N1} GB for {1}" -f ($need[$k] / 1GB), $k) } }
    Say ("  {0,6:N1} GB free on {1}" -f ($free / 1GB), [IO.Path]::GetPathRoot($root))
    if ($free -lt $sum + 1GB) {
        Stop-Start ("There is not enough space: {0:N0} GB more are needed on this drive." -f [Math]::Ceiling(($sum + 1GB - $free) / 1GB)),
                   "Make room, or move the port's folder to another drive. (-LinkGame leaves a game in a folder where it is instead of copying it.)" -Code 73
    }

    $msvc = $FromSource -and (Test-NeedsMsvc $root)
    if ($CheckOnly) {
        if ($msvc) { Say "  Microsoft's C++ files will be downloaded; Setup asks for a yes to their license: $license" }
        Say ""; Say "Everything is there that Setup needs."
        exit 0
    }
    if ($msvc -and -not $AcceptMsvcLicense -and -not $state.license) {
        Say ""
        Say "  Compiling needs C++ headers and libraries of Microsoft (about 400 MB, downloaded from Microsoft)."
        Say "  They are under the license of the Visual Studio Build Tools: $license"
        if (-not (Read-YesNo "  Do you accept this license?" "" 600)) {
            Stop-Start "Without them the game cannot be compiled here.", "Start Setup again to accept (or give -AcceptMsvcLicense)."
        }
    }
    # the makers' upscalers belong to the finished engine; who compiles it chooses, once. Without them the menu offers FSR 1 and FSR 2
    $up = @(if ($FromSource) { Get-MissingUpscalers $root })
    if ($Upscalers) { $state.upscalers = $Upscalers }
    if ($up.Count -and -not $state.upscalers) {
        Say ""
        Say ("  NVIDIA DLSS (for RTX cards) and AMD FSR 3.1 can be added: {0:N0} MB from their makers' pages on GitHub." -f (($up | ForEach-Object { $_.files.size } | Measure-Object -Sum).Sum / 1MB))
        Say "  They are under their makers' licenses, not the port's:"
        $up | ForEach-Object { Say "    $($_.label): $($_.license)" }
        Say "  The game works without them, with FSR 1 and FSR 2."
        $yes = Read-YesNo "  Do you accept these licenses and want them?" "" 600
        if ($null -ne $yes) { $state.upscalers = if ($yes) { "yes" } else { "no" } }
    }
    $state.license = [bool]($state.license -or $AcceptMsvcLicense -or $msvc)
    $state.link = [bool]$link
    $state.key = if ([IO.File]::Exists($about.key)) { $about.key } else { "" }
    if (-not $own) { $state.game = $from }
    Save-State $root $state
    if ($rp) { Set-Config $root "rpcs3" $rp }          # (the game's start finds saves with it)
    Say "  No more questions. This takes a while; closing the window is no harm, the next start goes on from there."

    Step 2 "The game's files"
    $near = if ($state.game) { $state.game } else { $disc }            # what belongs to the copy lies beside where it came from
    if ($folder -and -not $own) {      # (before 5.7 GB are copied for nothing)
        Get-Program $(if ($about.kind -eq "disc") { Join-Path $from "PS3_GAME" } else { $from }) $title $state $near
    }
    if ($own) { Say "  there already" }
    elseif ($link) {
        Remove-Junction $disc
        if ([IO.Directory]::Exists($disc)) { Stop-Start "$disc is a folder with files in it, so no link can take its place.", "Move it away, or start Setup without -LinkGame." }
        [void][IO.Directory]::CreateDirectory((Join-Path $root "game"))
        New-Junction $disc $from.TrimEnd('\')
        Say "  linked: your game must stay in $from"
    } else {
        Remove-Junction $disc
        $half = Join-Path $disc "PS3_GAME"
        if ($state.copying -and $state.copying -ne $about.title_id -and [IO.Directory]::Exists($half) -and -not [IO.File]::Exists($there)) { [IO.Directory]::Delete($half, $true) }      # (another copy's, broken off: the two would mix)
        $state.copying = $about.title_id; Save-State $root $state
        if ($about.kind -eq "image") {
            $with = @("-I", (Join-Path $script:tools "game_image.py"), "unpack", $from, (Join-Path $script:b "game\disc")) + @(if ($state.key) { "--dkey", $state.key })
            try { Invoke-Tool $script:py $with } catch { Stop-Start "The game could not be taken out of the disc image.", $_.Exception.Message, "Start Setup again to go on." -Code $(if ($_.Exception.Message -match "\bkey\b") { 84 } else { 0 }) }
        } elseif ($about.kind -eq "package") {
            $got = Invoke-GameCopy $script:py $script:tools @("package", $from) "unpacking your package"
            if ($got.why) { Stop-Start $got.why -Code $got.code }
        } else { Copy-Files @(Get-GameFiles $from $about.kind) $disc "your game" }
        $about = Read-Copy $disc $(if ($about.license) { $state.key })
        if ($about.why) { Stop-Start "The copy is not right:", $about.why -Code $about.code }
        Say "  done"
    }
    $id = $about.title_id
    $hdd = Join-Path $root "game\dev_hdd0\game"
    if (-not [IO.File]::Exists((Join-Path $hdd "$id\USRDIR\ne.bv"))) {
        $had = @(@(Get-Rpcs3Folders $rp "dev_hdd0") | ForEach-Object { Join-Path $_ "game" } | Where-Object { [IO.File]::Exists((Join-Path $_ "$id\USRDIR\ne.bv")) })
        if ($had.Count) { Copy-Files @(Get-Files $had[0] $id "$id\USRDIR\ne.bv") $hdd "what the game has installed in RPCS3" }
        elseif (-not $link) { Say "  the copy that a PS3 makes on its hard disk is not needed: the game reads the files where they are" }
    }

    Step 3 "The game's program and the system modules"
    Get-Program (Join-Path $disc "PS3_GAME") $title $state $near
    Say "  the game's program: right"
    # the modules: an RPCS3's when they are of the right version, else Sony's; of another version only when nothing else can be had
    $dir = Join-Path $root "firmware"
    foreach ($m in @(Get-MissingModules $root)) {
        $sprx = @(@(Get-Rpcs3Folders $rp "dev_flash") | ForEach-Object { Join-Path $_ "sys\external\$m.sprx" } | Where-Object { [IO.File]::Exists($_) })
        if (-not $sprx.Count) { continue }
        $prx = Join-Path $dir "$m.prx"
        try {
            Invoke-Decrypt $sprx[0] "$prx.rpcs3" $script:py $script:tools $rp
            if ((Get-FileSha "$prx.rpcs3") -eq $script:Firmware[$m]) { if ([IO.File]::Exists($prx)) { [IO.File]::Delete($prx) }; [IO.File]::Move("$prx.rpcs3", $prx) }
        } catch { Write-Log "$m from RPCS3: $($_.Exception.Message)" }
    }
    if (@(Get-MissingModules $root).Count) {
        try { Invoke-Tool $script:py @("-I", (Join-Path $script:tools "sony_files.py"), "firmware", (Join-Path $script:b "firmware")) "the PS3's system software" }
        catch {
            $why = $_.Exception.Message
            foreach ($m in @(Get-MissingModules $root)) {
                $prx = Join-Path $dir "$m.prx"
                if (-not (Test-Elf $prx) -and [IO.File]::Exists("$prx.rpcs3")) { [IO.File]::Move("$prx.rpcs3", $prx) }
                if (-not (Test-Elf $prx)) { Stop-Start "The PS3's system software is still missing.", $why -Code 74 }
            }
            Say "  $why"
        }
    }
    foreach ($m in $script:Firmware.Keys) {
        $prx = Join-Path $dir "$m.prx"
        if ([IO.File]::Exists("$prx.rpcs3")) { [IO.File]::Delete("$prx.rpcs3") }
        Say "  ${m}: $(if ((Get-FileSha $prx) -eq $script:Firmware[$m]) { 'right' } else { "of another system software than $($script:FirmwareFile.version), the tested one. It may not work" })"
    }

    Step 4 "The engine"
    $mem = 8; try { $mem = (Get-CimInstance Win32_ComputerSystem -OperationTimeoutSec 20).TotalPhysicalMemory / 1GB } catch {}
    $set = @{ PORT_JOBS = Get-BuildJobs ([Environment]::ProcessorCount) $mem }
    if ($script:b -ne $root) { $set.PORT_REAL_ROOT = $root }
    if ($FromSource) {
        $set.PORT_ENGINE = "build"
        Invoke-Tool $script:py (@("-I", (Join-Path $script:tools "fetch_tools.py")) + @(if ($state.license) { "--accept-msvc-license" }) + @(if ($state.upscalers -and $state.upscalers -ne "no") { "--upscalers"; if ($state.upscalers -ne "yes") { $state.upscalers } })) "downloading" $null $set
        Invoke-Tool $script:py @("-I", (Join-Path $script:tools "build_deps.py")) "compiling glslang" { param($l) Write-Log $l } $set
    } else {
        foreach ($k in "PORT_ENGINE", "PORT_LLVM", "PORT_COUNTS") { $set[$k] = "" }        # (what somebody has set on this PC is for other builds)
        Say "  finished: it came with the download"
    }

    Step 5 "Translating and compiling the game"
    $stamp = Get-TranslationStamp $root
    if ($state.stamp -ne $stamp) { $state.stamp = $stamp; $state.built = @() }
    $words = [ordered]@{ inputs = "checking"; ppu = "translating the game's program"; firmware = "translating the system modules"; spu = "translating the SPU programs"
                         jobs = "translating the SPU jobs"; engine = $(if ($FromSource) { "compiling the engine" } else { "putting the engine in place" }); module = "compiling the game" }
    $which = if ([IO.File]::Exists($edition)) { "--title-file", (Join-Path $script:b "work\edition\title.json") } else { "--title", $title.title_id }
    foreach ($s in $words.Keys) {
        if ($state.built -contains $s) { Say "  $($words[$s]): done before"; continue }
        $t0 = Get-Date
        $step = { Invoke-Tool $script:py (@(Join-Path $script:tools "rebuild.py") + $which + @("--only", $s)) $words[$s] { param($l) Write-Log $l } $set }
        try {
            try { & $step }
            catch {              # these two go on where they stopped: a compiler that a virus scanner or the memory stopped once gets a second chance
                if ($s -notin "engine", "module") { throw }
                Say "  $($words[$s]) stopped, once more"
                Write-Log $_.Exception.Message
                & $step
            }
        } catch { Stop-Start "This step did not work: $($words[$s])", $_.Exception.Message, "More about it: $(Join-Path $root "work\logs\$s.log")", "Start Setup again to go on from this step." }
        Say ("  {0}: done ({1:N0} min)" -f $words[$s], [Math]::Ceiling(((Get-Date) - $t0).TotalMinutes))
        if ($s -in "ppu", "firmware", "spu", "jobs") { $state.built = @($state.built) + $s; Save-State $root $state }     # (the other steps look themselves for what is left)
    }
    $build = Join-Path $root "work\port\build"
    $gone = @("InfamousRecomp.exe", "SDL3.dll" | Where-Object { -not [IO.File]::Exists((Join-Path $build $_)) })
    if (-not ("InfamousGame.dll", "InfamousGame_v2.dll" | Where-Object { [IO.File]::Exists((Join-Path $build $_)) })) { $gone += "InfamousGame.dll" }
    if ($gone.Count) { Stop-Start "The game was built, but $($gone -join ', ') is not in $build", "An antivirus program may have taken it away: let it leave this folder alone, then start Setup again." -Code 83 }
    $state.game = ""; $state.key = ""; $state.copying = ""; $state.upscalers = ""     # (a later Setup asks again when they are not there)
    Save-State $root $state
    # Also after an update of the port or of the graphics driver: what is there already is not made again. Never a reason to
    # stop: whatever is missing afterwards the game makes itself.
    $start = Join-Path $PSScriptRoot "start_game.ps1"
    if (-not $NoShaders -and [IO.File]::Exists($start)) {
        Say "  preparing the shaders for this PC's graphics card (some minutes on a slow PC)"
        try { & $start -PrepareShaders -NoWait; Write-Log "shaders: $LASTEXITCODE" }
        catch { Write-Log "shaders: $($_.Exception.Message)"; Say "  The shaders could not be prepared. The game makes them at its title screen." }
    }
    Say ""
    Say "The game is ready. Start it with `"Play inFAMOUS.cmd`" in $root"
    if (-not $FromSource) {
        $freed = Remove-OldTools $root
        if ($freed -gt 100MB) { Say ("The build tools of an older version are not needed any more: {0:N1} GB are free again." -f ($freed / 1GB)) }
    }
} catch [System.OperationCanceledException] {
    Say ""; Say $_.Exception.Message
    $status = 1
} catch {
    Say ""; Say "Setup stopped: $($_.Exception.Message)"
    if ($script:log) { Say "What it did is in $(Join-Path $root 'work\logs\setup.log'). Start Setup again to go on from there." }
    Write-Log ($_.InvocationInfo.PositionMessage + "`r`n" + $_.ScriptStackTrace)
    $status = 1
} finally {
    if ($script:log) { $script:log.Close() }
}
exit $status
