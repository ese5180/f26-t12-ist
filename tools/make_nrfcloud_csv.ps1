# Ask every connected board for its fleet identity and write the nRF Cloud
# device import file.
#
#   powershell -ExecutionPolicy Bypass -File tools\make_nrfcloud_csv.ps1
#   powershell -ExecutionPolicy Bypass -File tools\make_nrfcloud_csv.ps1 -Ports COM7,COM8
#
# For each serial port (by default the J-Link CDC UART ports, or every port
# if none is named that way) it sends `fleet_info` to the board's shell and
# prints one line: "COM7: <hardware id>  <software type> <version>  <hardware>".
# The hardware IDs are written to nrfcloud_devices.csv at the repository root
# (columns device_serial,hardware_version) for Fleet -> Devices ->
# Create Devices using CSV. Close every serial terminal first: a port that is
# open elsewhere cannot be read.

param(
    [string[]]$Ports,
    [string]$Out,
    [int]$Baud = 115200,
    [int]$TimeoutMs = 2000
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Out) { $Out = Join-Path $root 'nrfcloud_devices.csv' }

if (-not $Ports) {
    $Ports = @(Get-CimInstance Win32_PnPEntity -Filter "Name LIKE '%JLink CDC UART%'" |
        ForEach-Object { if ($_.Name -match '\((COM\d+)\)') { $Matches[1] } })
    if ($Ports.Count -eq 0) {
        $Ports = @([System.IO.Ports.SerialPort]::GetPortNames())
    }
}
$Ports = @($Ports | Sort-Object -Unique | Sort-Object { [int]($_ -replace '\D', '') })
if ($Ports.Count -eq 0) {
    Write-Host "make_nrfcloud_csv: no serial ports found. Connect the boards by USB."
    exit 1
}

$ansi = [string][char]27 + '\[[0-9;]*[A-Za-z]'

# Send `fleet_info` to the shell on one port and return what came back.
function Read-FleetInfo([string]$port) {
    $sp = New-Object System.IO.Ports.SerialPort $port, $Baud, 'None', 8, 'One'
    $sp.ReadTimeout = 200
    $sp.DtrEnable = $false
    $sp.RtsEnable = $false
    try {
        $sp.Open()
        $sp.Write("`r")
        Start-Sleep -Milliseconds 200
        $sp.DiscardInBuffer()
        $sp.Write("fleet_info`r")
        $text = ''
        $deadline = (Get-Date).AddMilliseconds($TimeoutMs)
        while ((Get-Date) -lt $deadline -and $text -notmatch 'hardware:\s*\S+') {
            Start-Sleep -Milliseconds 100
            $text += $sp.ReadExisting()
        }
        return ($text -replace $ansi, '')
    }
    finally {
        if ($sp.IsOpen) { $sp.Close() }
        $sp.Dispose()
    }
}

$rows = @()
foreach ($port in $Ports) {
    try {
        $text = Read-FleetInfo $port
    }
    catch {
        Write-Host "${port}: cannot open ($($_.Exception.Message.Trim())). Close any serial terminal on it."
        continue
    }
    $dev = [regex]::Match($text, 'device:\s*(\S+)')
    $sw = [regex]::Match($text, 'software:\s*(\S+)\s+(\S+)')
    $hw = [regex]::Match($text, 'hardware:\s*(\S+)')
    if (-not ($dev.Success -and $sw.Success -and $hw.Success)) {
        Write-Host "${port}: no fleet_info answer (not a fleet board, or still booting)"
        continue
    }
    $serial = $dev.Groups[1].Value
    $type = $sw.Groups[1].Value
    $ver = $sw.Groups[2].Value
    $hwv = $hw.Groups[1].Value
    $note = ''
    if ($type -eq 'ist') { $note = '   <- no role: see guide Part 2.4 step 3' }
    Write-Host ("{0}: {1}  {2} {3}  {4}{5}" -f $port, $serial, $type, $ver, $hwv, $note)
    $rows += [pscustomobject]@{ device_serial = $serial; hardware_version = $hwv }
}

if ($rows.Count -eq 0) {
    Write-Host "make_nrfcloud_csv: no boards answered; $Out left unchanged."
    exit 1
}

$lines = @('device_serial,hardware_version') + @($rows | ForEach-Object { "$($_.device_serial),$($_.hardware_version)" })
Set-Content -Path $Out -Value $lines -Encoding ascii
Write-Host "make_nrfcloud_csv: wrote $($rows.Count) device(s) to $Out"
