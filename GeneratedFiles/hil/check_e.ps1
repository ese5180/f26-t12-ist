# Check E (MOT-06..09): drive hub (COM5) and tag (COM6) on a timed schedule
# and log both consoles with timestamps (seconds from start).
#   powershell -File check_e.ps1 -Log ..\saleae\E_console.txt
param([string]$Hub = "COM5", [string]$Tag = "COM6", [string]$TagJlink = "760228289",
      [string]$Log = "E_console.txt", [string]$Repo = "C:\Users\Alex\git\f26-t12-ist")

# t (s), port or "reset", command
$plan = @(
  @(0,   "hub", "uwb scan 3"),
  @(4,   "hub", "uwb track 0 6b36 7715"),          # phase 1: gating off at boot
  @(26,  "hub", "uwb motion 6b36 on"),             # phase 2: on + still
  @(48,  "tag", "motion selftest 200"),            # phase 3: wiggle substitute
  @(58,  "hub", "uwb mode bench 2"),               # phase 4: bench turns gating off
  @(64,  "hub", "uwb track 0 6b36 7715"),          #          then tracking again
  @(86,  "reset", ""),                             # phase 5: tag reboot
  @(110, "hub", "uwb stop"),
  @(115, "end", "")
)

function Open-Port($name) {
  $p = New-Object System.IO.Ports.SerialPort $name, 115200, 'None', 8, 'One'
  $p.ReadTimeout = 50
  $p.Open()
  $p.DiscardInBuffer()
  return $p
}
$ports = @{ hub = (Open-Port $Hub); tag = (Open-Port $Tag) }
$buf = @{ hub = ""; tag = "" }
$sw = [System.Diagnostics.Stopwatch]::StartNew()
$out = New-Object System.Collections.Generic.List[string]
$i = 0

function Drain {
  foreach ($k in @("hub", "tag")) {
    try { $buf[$k] += $ports[$k].ReadExisting() } catch { }
    while ($buf[$k].Contains("`n")) {
      $n = $buf[$k].IndexOf("`n")
      $line = ($buf[$k].Substring(0, $n) -replace "`e\[[0-9;]*[A-Za-z]", "").TrimEnd("`r")
      $buf[$k] = $buf[$k].Substring($n + 1)
      if ($line.Trim() -ne "") { $out.Add(("{0,8:F3} {1} {2}" -f $sw.Elapsed.TotalSeconds, $k, $line)) }
    }
  }
}

while ($true) {
  Drain
  if ($i -lt $plan.Count -and $sw.Elapsed.TotalSeconds -ge $plan[$i][0]) {
    $step = $plan[$i]
    $out.Add(("{0,8:F3} >>> {1} {2}" -f $sw.Elapsed.TotalSeconds, $step[1], $step[2]))
    if ($step[1] -eq "end") { break }
    if ($step[1] -eq "reset") {
      Start-Process -NoNewWindow -FilePath "cmd.exe" -ArgumentList "/c `"$Repo\tools\ncs.cmd nrfutil device reset --serial-number $TagJlink`"" | Out-Null
    } else {
      $ports[$step[1]].Write($step[2] + "`r")
    }
    $i++
  }
  Start-Sleep -Milliseconds 10
}
foreach ($p in $ports.Values) { $p.Close() }
$out | Set-Content -Encoding ascii $Log
