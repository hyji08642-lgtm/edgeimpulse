param(
  [Parameter(Mandatory=$false)]
  [string]$DataDir = "",
  [switch]$SkipUpload,
  [switch]$SkipTrain,
  [switch]$DownloadOnly,
  [string]$ProjectId = "1068321"
)

$ErrorActionPreference = "Stop"

# ─── read API key ───
$envFile = Join-Path $PSScriptRoot ".env"
if (!(Test-Path $envFile)) { Write-Error ".env not found at $envFile"; exit 1 }
$keyLine = Get-Content $envFile | Where-Object { $_ -match 'EI_API_KEY=(.+)' }
if (!$keyLine) { Write-Error "EI_API_KEY not found in .env"; exit 1 }
$key = $matches[1]
$proj = $ProjectId

$api = "https://studio.edgeimpulse.com/v1/api"
$ingest = "https://ingestion.edgeimpulse.com"

function ei($method, $url, $body) {
  $args = @("-s", "-X", $method, "-H", "x-api-key: $key")
  if ($body) {
    $tmp = [System.IO.Path]::GetTempFileName()
    [System.IO.File]::WriteAllText($tmp, $body)
    $args += @("-H", "Content-Type: application/json", "-d", "@$tmp")
  }
  $r = curl.exe @args $url 2>&1
  if ($body) { Remove-Item $tmp -Force }
  return $r
}

function ei_file($url, $outPath) {
  curl.exe -s -o $outPath -H "x-api-key: $key" $url 2>&1
}

function poll($jobId, $desc) {
  Write-Host "Polling $desc (job $jobId)..." -ForegroundColor Yellow
  while ($true) {
    Start-Sleep -Seconds 15
    $s = ei "GET" "$api/$proj/jobs/$jobId/status" | ConvertFrom-Json
    if ($s.job.finished) {
      if ($s.job.finishedSuccessful) { Write-Host "  OK" -ForegroundColor Green; return }
      $log = ei "GET" "$api/$proj/jobs/$jobId/stdout"
      Write-Error "Job failed:`n$log"
    }
    Write-Host "." -NoNewline
  }
}

# ─── Step 0: clear existing data ───
Write-Host "=== Clearing existing data ===" -ForegroundColor Cyan
$r = ei "POST" "$api/$proj/raw-data/delete-all"
Write-Host "  $r"

# ─── Step 1: Upload dataset ───
if (!$SkipUpload -and $DataDir) {
  Write-Host "=== Uploading dataset from $DataDir ===" -ForegroundColor Cyan
  if (!(Test-Path $DataDir)) { Write-Error "Data directory not found: $DataDir"; exit 1 }

  $classDirs = Get-ChildItem -Directory $DataDir
  if ($classDirs.Count -eq 0) { Write-Error "No class subdirectories found in $DataDir"; exit 1 }

  $totalFiles = 0
  foreach ($clsDir in $classDirs) {
    $cls = $clsDir.Name
    $files = Get-ChildItem -File -Path "$($clsDir.FullName)\*" -Include "*.jpg", "*.jpeg", "*.png"
    $count = 0
    foreach ($f in $files) {
      $resp = curl.exe -s -X POST -H "x-api-key: $key" -H "x-label: $cls" -F "data=@$($f.FullName)" "$ingest/api/training/files" 2>&1
      $count++
      $totalFiles++
      if ($totalFiles % 10 -eq 0) { Write-Host "  Uploaded $totalFiles files..." }
    }
    Write-Host "  Class '$cls': $count files" -ForegroundColor Green
  }
  Write-Host "  Total: $totalFiles files uploaded" -ForegroundColor Green

  # rebalance train/test split
  Write-Host "  Rebalancing train/test split..."
  $r = ei "POST" "$api/$proj/rebalance" '{"type":"split"}'
  Write-Host "  $r"
} else {
  Write-Host "=== Skipping upload ===" -ForegroundColor DarkYellow
}

# ─── Step 2: Configure impulse ───
if (!$SkipTrain) {
  Write-Host "=== Configuring impulse ===" -ForegroundColor Cyan
  $impulseBody = @{
    inputBlocks = @(@{
      id = 1
      type = "image"
      name = "Images"
      title = "Image data"
      imageWidth = 96
      imageHeight = 96
      resizeMode = "squash"
    })
    dspBlocks = @(@{
      id = 2
      type = "image"
      name = "Image"
      axes = @("image")
      title = "Image"
      implementationVersion = 1
    })
    learnBlocks = @(@{
      id = 3
      type = "keras-transfer-image"
      name = "Transfer learning"
      dsp = @(2)
      title = "Transfer learning (Images)"
    })
  } | ConvertTo-Json -Compress -Depth 10

  $r = ei "POST" "$api/$proj/impulse" $impulseBody
  Write-Host "  $r"

  # ─── Step 3: Generate features ───
  Write-Host "=== Generating features ===" -ForegroundColor Cyan
  $r = ei "POST" "$api/$proj/jobs/generate-features" '{"dspId":2,"calculateFeatureImportance":false}'
  $j = $r | ConvertFrom-Json
  if ($j.id) { poll $j.id "feature generation" }

  # ─── Step 4: Train ───
  Write-Host "=== Training model ===" -ForegroundColor Cyan
  $trainBody = '{"trainingCycles":20,"learningRate":0.0005}'
  $r = ei "POST" "$api/$proj/jobs/train/keras/3" $trainBody
  $j = $r | ConvertFrom-Json
  if ($j.id) { poll $j.id "training" }
  Write-Host "  Training complete!" -ForegroundColor Green

  # ─── Step 5: Build + download Arduino library ───
  Write-Host "=== Building Arduino library ===" -ForegroundColor Cyan
  $r = ei "POST" "$api/$proj/jobs/build-ondevice-model?type=arduino" '{"engine":"tflite-eon"}'
  $j = $r | ConvertFrom-Json
  if ($j.id) { poll $j.id "library build" }

  $zipPath = Join-Path $PSScriptRoot "gesture_model.zip"
  Write-Host "  Downloading to $zipPath ..."
  ei_file "$api/$proj/deployment/download?type=arduino" $zipPath
  Write-Host "  Downloaded!" -ForegroundColor Green

  # ─── Install Arduino library ───
  $sketchbook = (& "C:\ArduinoCLI\arduino-cli.exe" config get directories.user | Select-Object -First 1).Trim().Trim('"')
  $libDir = Join-Path $sketchbook "libraries"
  $extractDir = Join-Path $libDir "gesture_inferencing"

  if (Test-Path $extractDir) {
    Write-Host "  Removing old library at $extractDir ..."
    Remove-Item -Recurse -Force $extractDir
  }

  Write-Host "  Extracting library to $libDir ..."
  $zip = Get-ChildItem -Path $zipPath
  if ($zip.Length -gt 0) {
    # Check if nested folder structure
    $tempDir = Join-Path $env:TEMP "ei_extract_$(Get-Random)"
    Expand-Archive -Path $zipPath -DestinationPath $tempDir
    $subItems = Get-ChildItem $tempDir
    if ($subItems.Count -eq 1 -and (Test-Path (Join-Path $subItems[0].FullName "src"))) {
      # Nested one level
      Move-Item -Path (Join-Path $subItems[0].FullName "*") -Destination $extractDir -Force
      Remove-Item -Recurse -Force $tempDir
    } else {
      Remove-Item -Recurse -Force $tempDir
      Expand-Archive -Path $zipPath -DestinationPath $extractDir
    }
  }

  if (Test-Path (Join-Path $extractDir "src\gesture_inferencing.h")) {
    Write-Host "  Library installed: $extractDir" -ForegroundColor Green
  } else {
    Write-Host "  WARNING: Check library structure at $extractDir" -ForegroundColor Yellow
    Get-ChildItem $extractDir -Recurse -Depth 2 | Select-Object FullName | ForEach-Object { Write-Host "    $($_.FullName)" }
  }

  Write-Host ""
  Write-Host "=== NEXT STEPS ===" -ForegroundColor Magenta
} else {
  Write-Host "=== Skipping impulse/train ===" -ForegroundColor DarkYellow
}
