# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Plays a WAV file and logs every change of the Windows 11 Live Captions text
# (read through UI Automation) as JSON lines: {"t": seconds, "text": "..."}.
#
# Usage: powershell -ExecutionPolicy Bypass -File capture-livecaptions.ps1 -Wav it40.wav
param(
    [Parameter(Mandatory = $true)][string]$Wav,
    [string]$Out = "windows.jsonl",
    [int]$PollMs = 80,
    [int]$TailSeconds = 12
)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes

$AE = [System.Windows.Automation.AutomationElement]
$Scope = [System.Windows.Automation.TreeScope]
$byClass = New-Object System.Windows.Automation.PropertyCondition($AE::ClassNameProperty, "LiveCaptionsDesktopWindow")
$byId = New-Object System.Windows.Automation.PropertyCondition($AE::AutomationIdProperty, "CaptionsTextBlock")

function Get-CaptionWindow { return $AE::RootElement.FindFirst($Scope::Children, $byClass) }

# The text element exists only while captions are shown, so look it up each time.
function Get-Caption($window) {
    try {
        $element = $window.FindFirst($Scope::Descendants, $byId)
        if ($null -eq $element) { return "" }
        return [string]$element.Current.Name
    } catch {  # the element vanished between two reads
        return ""
    }
}

$wavPath = (Resolve-Path -LiteralPath $Wav).ProviderPath
$outPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Out)

$player = New-Object System.Media.SoundPlayer $wavPath
$player.Load()

# Duration from the WAV header (byte rate at offset 28); PCM only, like SoundPlayer.
$stream = [System.IO.File]::OpenRead($wavPath)
try {
    $header = New-Object byte[] 44
    [void]$stream.Read($header, 0, 44)
    $duration = ($stream.Length - 44) / [BitConverter]::ToUInt32($header, 28)
} finally { $stream.Dispose() }

$window = Get-CaptionWindow
if ($null -eq $window) {
    throw "Live Captions is not running: press Win+Ctrl+L, wait until it is ready, then retry."
}
if ((Get-Caption $window) -ne "") {
    throw "Live Captions already shows some text: close it, open it again with Win+Ctrl+L, then retry."
}

Write-Host ("Playing {0:N0} s of audio. Do not play anything else." -f $duration)
$writer = New-Object System.IO.StreamWriter($outPath, $false, (New-Object System.Text.UTF8Encoding($false)))
$last = ""
$count = 0
try {
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $player.Play()
    while ($clock.Elapsed.TotalSeconds -lt ($duration + $TailSeconds)) {
        $text = Get-Caption $window
        if ($text -ne "" -and $text -cne $last) {
            $entry = [ordered]@{ t = [Math]::Round($clock.Elapsed.TotalSeconds, 3); text = $text }
            $writer.WriteLine((ConvertTo-Json -InputObject $entry -Compress))
            $last = $text
            $count++
        }
        Start-Sleep -Milliseconds $PollMs
    }
} finally {
    $player.Stop()
    $writer.Dispose()
}
Write-Host "$count changes saved in $outPath"
if ($count -eq 0) { Write-Warning "No captions were read: check the caption language and the default output device." }
