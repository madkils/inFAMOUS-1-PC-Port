# Everything that building the port needs, downloaded into tools-cache\ and deps\ (nothing is installed, no administrator): a
# Python of its own, then tools\fetch_tools.py with it, which says what it gets and how each file is checked. What is there
# already is kept. Setup.cmd does the same.
#   tools\fetch_tools.ps1 [-AcceptMsvcLicense]      the license: https://go.microsoft.com/fwlink/?LinkId=2179911
param([switch]$AcceptMsvcLicense)
$ErrorActionPreference = "Stop"
. (Join-Path $PSScriptRoot "setup_lib.ps1")
$py = Install-Python (Split-Path -Parent $PSScriptRoot)
Invoke-Tool $py (@("-I", (Join-Path $PSScriptRoot "fetch_tools.py")) + @(if ($AcceptMsvcLicense) { "--accept-msvc-license" }))
