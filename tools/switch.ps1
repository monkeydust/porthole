# Switches the Radar 360 between the stock radar firmware and the photo viewer.
#
#   .\switch.ps1 photos   # upload the photo viewer through the stock updater
#   .\switch.ps1 radar    # boot the stock firmware
#
# The device is found at radar.local unless you pass -Device or set RADAR_DEVICE.
#
# The viewer is always uploaded through the STOCK updater, which writes the
# spare slot. The viewer's own /ota would overwrite the stock slot, so it is
# never used here.
param(
    [Parameter(Mandatory)][ValidateSet('photos', 'radar')][string]$Mode,
    [string]$Device = $(if ($env:RADAR_DEVICE) { $env:RADAR_DEVICE } else { 'radar.local' })
)
$ErrorActionPreference = 'Stop'
$image = Join-Path $PSScriptRoot '..\viewer\.pio\build\radar\firmware.bin'
if ($Mode -eq 'photos' -and -not (Test-Path $image)) { throw "Build the viewer first (pio run in viewer\): $image is missing." }
# Name lookup can take seconds, longer than the checks below wait, so do it once.
if ($Device -notmatch '^\d+\.\d+\.\d+\.\d+$') {
    $found = [System.Net.Dns]::GetHostAddresses($Device) | Where-Object { $_.AddressFamily -eq 'InterNetwork' } | Select-Object -First 1
    if (-not $found) { throw "Cannot find $Device on the network. Pass -Device <ip address>." }
    $Device = $found.IPAddressToString
}

function Get-Running {
    # Returns 'viewer', 'stock' or $null.
    try { $null = Invoke-WebRequest "http://$Device/api/state" -TimeoutSec 3 -UseBasicParsing; return 'viewer' } catch { }
    try { $null = Invoke-WebRequest "http://$Device/api/status" -TimeoutSec 3 -UseBasicParsing; return 'stock' } catch { }
    return $null
}

function Wait-For([string]$want, [int]$seconds = 60) {
    $deadline = (Get-Date).AddSeconds($seconds)
    while ((Get-Date) -lt $deadline) {
        if ((Get-Running) -eq $want) { return $true }
        Start-Sleep -Seconds 2
    }
    return $false
}

$now = Get-Running
if (-not $now) { throw "No answer from $Device." }

if ($now -eq 'viewer') {
    # Either way the device goes through stock first: to stay there, or to take a fresh viewer upload.
    $null = Invoke-WebRequest "http://$Device/boot-other" -Method Post -TimeoutSec 8 -UseBasicParsing
    Start-Sleep -Seconds 3
    if (-not (Wait-For 'stock')) { throw 'Stock firmware did not come up.' }
}
if ($Mode -eq 'radar') { 'Radar firmware is running.'; return }

# Stock refuses an upload until it has finished its own start-up checks.
$deadline = (Get-Date).AddSeconds(90)
do {
    $out = & curl.exe -sS -m 180 -X POST "http://$Device/api/ota" -H 'Content-Type: application/octet-stream' --data-binary "@$image" -w ' [%{http_code}]'
    if ($out -match '\[200\]$') { break }
    Start-Sleep -Seconds 5
} while ((Get-Date) -lt $deadline)
if ($out -notmatch '\[200\]$') { throw "Upload was not accepted: $out" }
Start-Sleep -Seconds 3
if (-not (Wait-For 'viewer')) { throw 'Photo viewer did not come up.' }
'Photo viewer is running.'
