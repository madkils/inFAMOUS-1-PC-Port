# What tools\update_check.ps1 and tools\update_port.ps1 both need. Dot-sourced. (Linux: tools/update_check.py)
$script:Repo = "madkils/inFAMOUS-1-PC-Port"
# (tests: a server on this PC in GitHub's place; no other address is taken)
$script:Api = if ($env:PORT_SETUP_API -match '^http://127\.0\.0\.1:\d+$') { $env:PORT_SETUP_API } else { "https://api.github.com" }

# "v0.1.0" out of port-version.txt, or "" where the folder did not come out of a release's zip
function Read-PortVersion([string]$Root) {
    try { if ([IO.File]::ReadAllText((Join-Path $Root "port-version.txt")) -match '^Release (v\d+(?:\.\d+){1,3}) [^\n]*\n\s*(\S+) [0-9a-f]{40}\s*$' -and $Matches[2] -eq $script:Repo) { return $Matches[1] } } catch {}
    ""
}
# as numbers: v0.10.0 is newer than v0.9.1, and v0.2 is v0.2.0
function ConvertTo-Version([string]$Name) {
    if ($Name -notmatch '^v?(\d{1,6}(?:\.\d{1,6}){0,3})(?![\d.])') { return $null }
    $n = @($Matches[1] -split '\.') + "0", "0", "0"
    [version]($n[0..3] -join ".")
}

# Who sees to new versions in this folder: "" = these scripts, else "recomplauncher", "git", or "none" (no release's zip)
function Get-UpdatesBy([string]$Root) {
    if ($env:RECOMPLAUNCHER -eq "1" -or $env:RECOMPLAUNCHER_DATA -or [IO.Directory]::Exists((Join-Path $Root "recompdata"))) { return "recomplauncher" }
    if ([IO.Directory]::Exists((Join-Path $Root ".git")) -or [IO.File]::Exists((Join-Path $Root ".git"))) { return "git" }
    if (-not (Read-PortVersion $Root)) { return "none" }
    ""
}

# GitHub's public list, without signing in. Nothing about this PC or the player goes out. $ETag: of the answer that is known already; the same one
# again is only a short "304". Without any answer (offline) it throws.
function Get-NewestRelease([string]$ETag = "", [int]$Timeout = 5000) {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    $q = [Net.HttpWebRequest]::Create("$($script:Api)/repos/$($script:Repo)/releases/latest")
    $q.UserAgent = "port-setup"; $q.Accept = "application/vnd.github+json"; $q.Timeout = $Timeout; $q.ReadWriteTimeout = $Timeout
    if ($q.Proxy) { $q.Proxy.Credentials = [Net.CredentialCache]::DefaultCredentials }
    if ($ETag) { $q.Headers["If-None-Match"] = $ETag }
    try { $a = $q.GetResponse() } catch [Net.WebException] { $a = $_.Exception.Response; if (-not $a) { throw } }
    try {
        $r = @{ Code = [int]$a.StatusCode; ETag = [string]$a.Headers["ETag"]; Reset = [string]$a.Headers["X-RateLimit-Reset"]; Release = $null }
        if ($r.Code -eq 200) { $r.Release = (New-Object IO.StreamReader ($a.GetResponseStream(), [Text.Encoding]::UTF8)).ReadToEnd() | ConvertFrom-Json }
        $r
    } finally { $a.Close() }
}
# The release's zip for Windows, or nothing: it is still being put together, or GitHub names no SHA-256 to check it by
function Get-PortZip($Release) {
    foreach ($a in @($Release.assets)) {
        if ($a.size -and $a.name -match '^inFAMOUS-port-v[\d.]+-Windows-x64\.zip$' -and [string]$a.digest -match '^sha256:([0-9a-fA-F]{64})$') {
            return [pscustomobject]@{ Name = [string]$a.name; Url = [string]$a.browser_download_url; Size = [long]$a.size; Sha256 = $Matches[1] }
        }
    }
}
