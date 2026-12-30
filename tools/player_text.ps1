# What the player reads and answers in the window of "Play inFAMOUS.cmd" and "Setup.cmd". Dot-sourced.
#   Say, Write-Log       a line on the screen and in the log, or only in the log ($script:log, a StreamWriter or $null)
#   Show-Progress        a line that the next one writes over
#   Stop-Start           ends the script with words for the player instead of an error report (an OperationCanceledException).
#                        -Code: what it is, for RecompLauncher (recomplauncher.json, "exit_codes"); kept in $global:PortStop, the words in $global:PortStopText
#   Read-YesNo           $true, $false, or $null when nobody answered
# $global:PortTell, when it is set (tools\recomplauncher.ps1), gets every line instead of the window: { param($Text, $Passing) }. Nobody is asked then.
$script:log = $null
$script:bar = 0; $script:barTime = [DateTime]::MinValue

# The log is what a player sends when something is wrong: the user's folder, which holds the user's name, goes in as <home>, as the game does it
# in its own two logs (engine/runtime/platform/stderr_relay.c).
$script:homes = @(foreach ($h in $env:USERPROFILE, $(try { (New-Object -ComObject Scripting.FileSystemObject).GetFolder($env:USERPROFILE).ShortPath } catch {})) {
    if ($h -and $h.Length -gt 3) { [regex]::Escape($h.TrimEnd("\")).Replace("\\", "[\\/]{1,2}") }
}) | Select-Object -Unique
function Hide-Home([string]$Text) {
    foreach ($h in $script:homes) { $Text = $Text -replace "$h(?![\w-])", "<home>" }
    $Text
}
function Write-Log([string]$Text) { if ($script:log) { $script:log.WriteLine((Hide-Home $Text)) } }
function Say([string]$Text) {
    if ($global:PortTell) { Write-Log $Text; & $global:PortTell $Text $false; return }
    if ($script:bar) { Write-Host ("`r" + " " * $script:bar + "`r") -NoNewline; $script:bar = 0 }
    Write-Host $Text
    Write-Log $Text
}
function Show-Progress([string]$Text) {
    if ($global:PortTell) { & $global:PortTell $Text $true; return }
    $file = $true; try { $file = [Console]::IsOutputRedirected } catch {}
    if ($file) {                                  # nothing can be written over in a file: now and then a line
        if (((Get-Date) - $script:barTime).TotalSeconds -ge 15) { $script:barTime = Get-Date; Write-Host $Text }
        return
    }
    $w = 78; try { $w = [Math]::Max(20, [Console]::WindowWidth - 2) } catch {}
    if ($Text.Length -gt $w) { $Text = $Text.Substring(0, $w) }
    Write-Host ("`r" + $Text.PadRight($script:bar)) -NoNewline
    $script:bar = [Math]::Max($script:bar, $Text.Length)
}
function Stop-Start([string[]]$Lines, [int]$Code = 0) {
    $global:PortStop = $Code; $global:PortStopText = ($Lines | Where-Object { $_ }) -join "`r`n"
    throw (New-Object System.OperationCanceledException $global:PortStopText)
}

# $Given: the answer of a caller without a keyboard, "yes" or "no". The key counts, not the letter: Y and N are the same keys
# when Windows is set to an Arabic keyboard.
function Read-YesNo([string]$Question, [string]$Given = "", [int]$Seconds = 120) {
    if ($Given) { return $Given -eq "yes" }
    if ($global:PortTell) { return $null }
    try {
        if ([Console]::IsInputRedirected) { return $null }
        while ([Console]::KeyAvailable) { [void][Console]::ReadKey($true) }
        Write-Host "$Question [Y = yes, N = no] " -NoNewline
        $end = (Get-Date).AddSeconds($Seconds)
        while ((Get-Date) -lt $end) {
            if (-not [Console]::KeyAvailable) { Start-Sleep -Milliseconds 100; continue }
            switch ([Console]::ReadKey($true).Key) {
                "Y" { Write-Host "yes"; return $true }
                "N" { Write-Host "no"; return $false }
            }
        }
        Write-Host ""
    } catch {}
    $null
}
