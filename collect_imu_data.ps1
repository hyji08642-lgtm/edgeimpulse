param(
  [Parameter(Mandatory=$true)]
  [string]$Port,
  [int]$DurationMs = 2000,
  [int]$BaudRate = 115200,
  [string]$OutDir = (Join-Path $PSScriptRoot "imu_dataset")
)

$counts = @{shake=0; wave=0; circle=0}

foreach ($g in @("shake","wave","circle")) {
  $d = Join-Path $OutDir $g
  if (!(Test-Path $d)) { New-Item -ItemType Directory -Path $d -Force | Out-Null }
}

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "  IMU Gesture Data Collector" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan
Write-Host "  Port: $Port"
Write-Host "  Record: ${DurationMs}ms per sample (~100Hz)"
Write-Host "  Output: $OutDir"
Write-Host ""
Write-Host "  Controls:" -ForegroundColor Yellow
Write-Host "    1  = Record SHAKE"
Write-Host "    2  = Record WAVE"
Write-Host "    3  = Record CIRCLE"
Write-Host "    R  = Show counts"
Write-Host "    Q  = Quit"
Write-Host ""

try {
  $serial = New-Object System.IO.Ports.SerialPort $Port, $BaudRate, None, 8, One
  $serial.ReadTimeout = 1500
  $serial.Open()

  $ready = $false
  for ($i = 0; $i -lt 50; $i++) {
    try {
      $line = $serial.ReadLine().Trim()
      if ($line -match "^OK:imu_gesture_serial") { $ready = $true; break }
      if ($line -match "^ERR:") { Write-Host "Board: $line" -ForegroundColor Red; exit 1 }
    } catch {}
  }
  if (!$ready) { Write-Host "Timeout. Check port & sketch." -ForegroundColor Red; $serial.Close(); exit 1 }
  Write-Host "Board ready!" -ForegroundColor Green
  Start-Sleep -Milliseconds 300
  $serial.DiscardInBuffer()
  Write-Host ""

  $buffer = [System.Collections.Generic.List[string]]::new()
  $recording = $false
  $recordLabel = ""
  $samplesNeeded = [int]($DurationMs / 10)
  $quit = $false

  while (!$quit) {
    if ([Console]::KeyAvailable) {
      $key = [Console]::ReadKey($true)
      $k = $key.KeyChar.ToString().ToUpper()
      if ($recording) {
        if ($k -eq "Q") { Write-Host "`n(stopping after current recording...)" -ForegroundColor Yellow }
        elseif ($k -eq "R") { Write-Host "`n(shake:$($counts.shake) wave:$($counts.wave) circle:$($counts.circle))" -ForegroundColor Magenta }
        else { Write-Host "`n  (recording in progress, wait...)" -ForegroundColor Yellow }
      } elseif ($k -eq "1") {
        $recordLabel = "shake"; $recording = $true; $buffer.Clear(); Write-Host ">> SHAKE... (2s)" -ForegroundColor Red -NoNewline
      } elseif ($k -eq "2") {
        $recordLabel = "wave"; $recording = $true; $buffer.Clear(); Write-Host ">> WAVE... (2s)" -ForegroundColor Green -NoNewline
      } elseif ($k -eq "3") {
        $recordLabel = "circle"; $recording = $true; $buffer.Clear(); Write-Host ">> CIRCLE... (2s)" -ForegroundColor Blue -NoNewline
      } elseif ($k -eq "R") {
        Write-Host "shake:$($counts.shake) wave:$($counts.wave) circle:$($counts.circle)" -ForegroundColor Magenta
      } elseif ($k -eq "Q") {
        $quit = $true
      }
    }

    try {
      $line = $serial.ReadLine().Trim()
      if ($line -match "^-?[\d.]+,-?[\d.]+,-?[\d.]+,-?[\d.]+,-?[\d.]+,-?[\d.]+$" -and $recording) {
        $buffer.Add($line)
        if ($buffer.Count % 20 -eq 0) { Write-Host "." -NoNewline }
        if ($buffer.Count -ge $samplesNeeded) {
          $counts[$recordLabel]++
          $n = $counts[$recordLabel]
          $fname = "{0}_{1:D3}.csv" -f $recordLabel, $n
          $outFile = Join-Path $OutDir $recordLabel $fname
          [System.IO.File]::WriteAllText($outFile, $buffer -join "`r`n")
          Write-Host " saved (#$n)" -ForegroundColor Green
          $recording = $false; $buffer.Clear()
        }
      }
    } catch {}
  }

  $serial.Close()
} catch {
  Write-Host "Error: $_" -ForegroundColor Red
}

Write-Host "`n========================================" -ForegroundColor Cyan
$total = 0; $counts.Values | ForEach-Object { $total += $_ }
Write-Host "  Done: shake=$($counts.shake) wave=$($counts.wave) circle=$($counts.circle) total=$total" -ForegroundColor Cyan
Write-Host "  Data: $OutDir" -ForegroundColor Cyan
Write-Host "========================================" -ForegroundColor Cyan
