# Is there a newer version? tools\start_game.ps1 runs this beside the game, which shows the answer: a notice, and F2 > Updates.
#   tools\update_check.ps1 [-Root <port folder>] [-Force] [-NoAsk] [-Watch]
#   -Force   ask GitHub now. Otherwise at most every 6 hours, and the last answer counts until then
#   -NoAsk   only the last answer ("Check automatically" is off)
#   -Watch   then stay and answer the menu's "Check now" (it writes work\update\check-now), for as long as the caller lives
# The answer is work\update\status.txt (engine\libs\video\vk_overlay_update_status.h); check.json beside it is what GitHub said last. Offline, without
# a release or with any other trouble there is a line in it that says so, and never more than that. Linux: tools/update_check.py
param([string]$Root = "", [switch]$Force, [switch]$NoAsk, [switch]$Watch)
$ErrorActionPreference = "Stop"
if (-not $Root) { $Root = Split-Path -Parent $PSScriptRoot }
. (Join-Path $PSScriptRoot "update_lib.ps1")
$dir = Join-Path $Root "work\update"
$cacheFile = Join-Path $Root "work\update\check.json"

# In one move: the game may be reading the old one this very moment
function Write-Whole([string]$Path, [string]$Text) {
    [void][IO.Directory]::CreateDirectory($dir)
    [IO.File]::WriteAllText("$Path.part", $Text, (New-Object Text.UTF8Encoding $false))
    for ($i = 0; ; $i++) {
        try { if ([IO.File]::Exists($Path)) { [IO.File]::Replace("$Path.part", $Path, [NullString]::Value) } else { [IO.File]::Move("$Path.part", $Path) }; return }
        catch { if ($i -ge 20) { throw }; Start-Sleep -Milliseconds 100 }
    }
}

# A release's text as plain lines: the game's menu has no headings, links or pictures, and its letters no emoji
function ConvertTo-Notes([string]$Text) {
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($l in $Text -split '\r?\n') {
        $l = $l -replace '[\uD800-\uDFFF\u2600-\u27BF\uFE0F\u200D]' -replace '!\[[^\]]*\]\([^)]*\)' -replace '\[([^\]]+)\]\([^)]+\)', '$1' -replace '<[^>]+>' -replace '\*\*|`'
        $l = $l -replace '^\s{0,3}#{1,6}\s*' -replace '^\s*>\s?' -replace '^(\s*)[*+]\s+', '$1- ' -replace '^\s*([-*_]\s*){3,}$' -replace '[\x00-\x1f]', ' '
        if ($l.Trim() -or ($out.Count -and $out[$out.Count - 1])) { $out.Add($l.TrimEnd()) }
        if ($out.Count -ge 120) { $out.Add("..."); break }
    }
    $out
}

function Invoke-Check([bool]$Now, [bool]$MayAsk) {
    $c = @{ asked = 0; wait = 0; etag = ""; tag = ""; title = ""; published = ""; zip = $false; notes = @(); error = "" }
    try { $j = [IO.File]::ReadAllText($cacheFile) | ConvertFrom-Json; foreach ($k in @($c.Keys)) { if ($null -ne $j.$k) { $c[$k] = $j.$k } } } catch {}
    $t = [DateTimeOffset]::UtcNow.ToUnixTimeSeconds()
    $due = $t -ge $c.wait -and ($t -ge $c.asked + 6 * 3600 -or $t -lt $c.asked)         # (asked in the future: the clock was wrong)
    if ($Now -or ($MayAsk -and $due)) {
        try {
            $r = Get-NewestRelease $(if ($c.tag) { $c.etag })
            $c.error = ""; $c.wait = 0
            if ($r.Code -eq 200) {
                $c.etag = $r.ETag; $c.tag = [string]$r.Release.tag_name; $c.title = [string]$r.Release.name; $c.zip = [bool](Get-PortZip $r.Release)
                $c.published = ([string]$r.Release.published_at -replace 'T.*$'); $c.notes = @(ConvertTo-Notes ([string]$r.Release.body))
                if (-not $c.zip) { $c.etag = "" }
            } elseif ($r.Code -eq 404) { $c.tag = "" }                  # not public, or nothing released yet
            elseif ($r.Code -in 403, 429) {
                $c.error = "GitHub is limiting questions from this network right now"; $c.wait = $t + 3600
                if ($r.Reset -match '^\d{9,11}$') { $c.wait = [Math]::Min([long]$r.Reset + 60, $t + 86400) }
            } elseif ($r.Code -ne 304) { $c.error = "GitHub answered $($r.Code)"; $c.wait = $t + 3600 }
            if (-not $c.error) { $c.asked = $t }
        } catch {
            $c.error = "GitHub could not be reached ($($_.Exception.GetBaseException().Message.Trim().TrimEnd('.')))"
            $c.wait = $t + 1800
        }
        Write-Whole $cacheFile ($c | ConvertTo-Json)
    }

    $mine = Read-PortVersion $Root; $new = ConvertTo-Version $c.tag; $state = "unknown"; $say = ""
    if (-not $new) {
        if ($c.error) { $state = "error"; $say = "$($c.error)." } else { $say = if ($c.asked) { "No release on GitHub yet." } else { "GitHub has not been asked yet." } }
    } else {
        $newer = $mine -and (ConvertTo-Version $mine) -lt $new
        if (-not $newer) { $state = "current" } elseif ($c.zip) { $state = "available" } else { $say = "The files of $($c.tag) are not there yet." }
        if ($c.error) { $say = "$($c.error)." }
    }
    $lines = @("state=$state", "installed=$mine", "message=$say")
    if ($new) { $lines += "latest=$($c.tag)", "title=$($c.title)", "published=$($c.published)", "url=https://github.com/$($script:Repo)/releases" }
    if ($c.asked) { $lines += "checked=" + [DateTimeOffset]::FromUnixTimeSeconds($c.asked).LocalDateTime.ToString("yyyy-MM-dd HH:mm", [Globalization.CultureInfo]::InvariantCulture) }
    $lines = @($lines | ForEach-Object { $_ -replace '[\x00-\x1f]+', ' ' })
    if ($state -eq "available") { $lines += @($c.notes | ForEach-Object { "notes=$_" }) }
    Write-Whole (Join-Path $dir "status.txt") (($lines -join "`n") + "`n")
}

if (-not (Read-PortVersion $Root)) { exit 0 }           # (nothing to compare with: a checkout)
try { Invoke-Check $Force (-not $NoAsk) } catch { if (-not $Watch) { Write-Host "No answer: $($_.Exception.Message)" } }
while ($Watch) {
    Start-Sleep -Seconds 2
    $ask = Join-Path $dir "check-now"
    try { if ([IO.File]::Exists($ask)) { [IO.File]::Delete($ask); Invoke-Check $true $true } } catch {}
}
exit 0
