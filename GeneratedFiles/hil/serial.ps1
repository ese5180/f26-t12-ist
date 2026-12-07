# Send shell lines to a board's console and print everything it answers.
#   powershell -File serial.ps1 -Port COM6 -Lines "uwb id;motion" -Seconds 2
# -Listen <s>: keep reading that long after the last line (for boot logs).
param([string]$Port, [string]$Lines = "", [double]$Seconds = 1.5, [double]$Gap = 0.3)
$sp = New-Object System.IO.Ports.SerialPort $Port, 115200, 'None', 8, 'One'
$sp.ReadTimeout = 100
$sp.NewLine = "`r`n"
$sp.Open()
Start-Sleep -Milliseconds 100
$sp.DiscardInBuffer()
$out = New-Object System.Text.StringBuilder
foreach ($l in ($Lines -split ";" | Where-Object { $_ -ne "" })) {
  $sp.Write($l + "`r")
  $t = [DateTime]::Now.AddSeconds($Gap)
  while ([DateTime]::Now -lt $t) { $null = $out.Append($sp.ReadExisting()); Start-Sleep -Milliseconds 20 }
}
$t = [DateTime]::Now.AddSeconds($Seconds)
while ([DateTime]::Now -lt $t) { $null = $out.Append($sp.ReadExisting()); Start-Sleep -Milliseconds 20 }
$sp.Close()
$s = $out.ToString() -replace "`e\[[0-9;]*[A-Za-z]", ""
Write-Output $s
