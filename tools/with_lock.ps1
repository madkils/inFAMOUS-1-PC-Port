# Run one heavy command (translate, build, game run) while holding the machine-wide lock that both ports share, so two
# of them never fight over the processor, the disk or the graphics card.
#   powershell -File tools\with_lock.ps1 -Who <name> -Cmd "<powershell command line>"
# config.local.json names the lock script ("lock"). Without one there is nothing to share, and the command just runs.
param(
    [Parameter(Mandatory = $true)][string]$Cmd,
    [string]$Who = "infamous1"
)
$root = Split-Path -Parent $PSScriptRoot
$cfg = Join-Path $root "config.local.json"
$lock = $null
if (Test-Path $cfg) { $lock = (Get-Content $cfg -Raw | ConvertFrom-Json).lock }
if ($lock) {
    if (-not (Test-Path $lock)) { Write-Error "config.local.json names a lock script that is not there: $lock"; exit 2 }
    & $lock -Who $Who -Cmd $Cmd
} else {
    Invoke-Expression $Cmd
}
exit $LASTEXITCODE
