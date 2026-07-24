param(
  [Parameter(Mandatory=$false)]
  [string]$DataDir = "",
  [switch]$SkipUpload,
  [switch]$SkipTrain,
  [switch]$DownloadOnly
)

$ErrorActionPreference = "Stop"

$envFile = Join-Path $PSScriptRoot ".env"
if (!(Test-Path $envFile)) { Write-Error ".env not found at $envFile"; exit 1 }
$keyLine = Get-Content $envFile | Where-Object { $_ -match 'EI_API_KEY=(.+)' }
if (!$keyLine) { Write-Error "EI_API_KEY not found in .env"; exit 1 }
$key = $matches[1]

$api = "https://studio.edgeimpulse.com/v1/api"
$ingest = "https://ingestion.edgeimpulse.com"

# Get or create project
$projResp = curl.exe -s -H "x-api-key: $key" "$api/projects"
$projInfo = $projResp | ConvertFrom-Json
$proj = $projInfo.projects[0].id
Write-Host "Using project ID: $proj ($($projInfo.projects[0].name))" -ForegroundColor Cyan

function ei($method, $url, $body) {
  if ($body) {
    $tempFile = [System.IO.Path]::GetTempFileName()
    [System.IO.File]::WriteAllText($tempFile, $body)
    $result = curl.exe -s -X $method -H "x-api-key: $key" -H "Content-Type: application/json" -d "@$tempFile" $url 2>&1
    Remove-Item $tempFile -Force
    return $result
  } else {
    return curl.exe -s -X $method -H "x-api-key: $key" $url 2>&1
  }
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

# Step 0: Clear existing data
Write-Host "=== Clearing existing data ===" -ForegroundColor Cyan
$r = ei "POST" "$api/$proj/raw-data/delete-all"
Write-Host "  $r"

# Step 1: Upload dataset
if (!$SkipUpload -and $DataDir) {
  Write-Host "=== Uploading IMU dataset from $DataDir ===" -ForegroundColor Cyan
  if (!(Test-Path $DataDir)) { Write-Error "Data directory not found: $DataDir"; exit 1 }

  $classDirs = Get-ChildItem -Directory $DataDir
  $totalFiles = 0
  foreach ($clsDir in $classDirs) {
    $cls = $clsDir.Name
    $files = Get-ChildItem -Path $clsDir.FullName -Filter "*.csv" -File
    $count = 0
    foreach ($f in $files) {
      $resp = curl.exe -s -X POST -H "x-api-key: $key" -H "x-label: $cls" -F "data=@$($f.FullName)" "$ingest/api/training/files" 2>&1
      $count++; $totalFiles++
      if ($totalFiles % 10 -eq 0) { Write-Host "  Uploaded $totalFiles files..." }
    }
    Write-Host "  Class '$cls': $count files" -ForegroundColor Green
  }
  Write-Host "  Total: $totalFiles files uploaded" -ForegroundColor Green

  Write-Host "  Rebalancing train/test split..."
  $r = ei "POST" "$api/$proj/rebalance" '{"type":"split"}'
  Write-Host "  $r"
} else {
  Write-Host "=== Skipping upload ===" -ForegroundColor DarkYellow
}

# Step 2: Configure impulse for IMU time-series
if (!$SkipTrain) {
  Write-Host "=== Deleting old impulse ===" -ForegroundColor Cyan
  curl.exe -s -X DELETE -H "x-api-key: $key" "$api/$proj/impulse" | Out-Null
  Write-Host "=== Configuring time-series impulse ===" -ForegroundColor Cyan
  $impulseBody = '{"inputBlocks":[{"id":1,"type":"time-series","name":"Time series data","title":"Time series data","windowSizeMs":2000,"windowIncreaseMs":500,"frequencyHz":100,"padZeros":true}],"dspBlocks":[{"id":2,"type":"spectral-analysis","name":"Spectral features","axes":["accelX","accelY","accelZ","gyroX","gyroY","gyroZ"],"title":"Spectral features","implementationVersion":4}],"learnBlocks":[{"id":3,"type":"keras","name":"Classifier","dsp":[2],"title":"Classification"}]}'

  $r = ei "POST" "$api/$proj/impulse" $impulseBody
  Write-Host "  $r"

  # Generate features
  Write-Host "=== Generating features ===" -ForegroundColor Cyan
  $r = ei "POST" "$api/$proj/jobs/generate-features" '{"dspId":2,"calculateFeatureImportance":false}'
  $j = $r | ConvertFrom-Json
  if ($j.id) { poll $j.id "feature generation" }

  # Train
  Write-Host "=== Training model ===" -ForegroundColor Cyan
  $r = ei "POST" "$api/$proj/jobs/train/keras/3" '{"trainingCycles":100,"learningRate":0.005}'
  $j = $r | ConvertFrom-Json
  if ($j.id) { poll $j.id "training" }
  Write-Host "  Training complete!" -ForegroundColor Green

  # Build Arduino library
  Write-Host "=== Building Arduino library ===" -ForegroundColor Cyan
  $r = ei "POST" "$api/$proj/jobs/build-ondevice-model?type=arduino" '{"engine":"tflite-eon"}'
  $j = $r | ConvertFrom-Json
  if ($j.id) { poll $j.id "library build" }

  $zipPath = Join-Path $PSScriptRoot "imu_gesture_model.zip"
  Write-Host "  Downloading to $zipPath ..."
  ei_file "$api/$proj/deployment/download?type=arduino" $zipPath
  Write-Host "  Downloaded!" -ForegroundColor Green

  # Install Arduino library
  $sketchbook = (& "C:\ArduinoCLI\arduino-cli.exe" config get directories.user | Select-Object -First 1).Trim().Trim('"')
  if ([string]::IsNullOrWhiteSpace($sketchbook) -or !(Test-Path $sketchbook)) {
    Write-Host "  WARNING: Could not find Arduino sketchbook directory" -ForegroundColor Yellow
    Write-Host "  ZIP downloaded to $zipPath - install manually" -ForegroundColor Yellow
  } else {
    $libDir = Join-Path $sketchbook "libraries"
    if (!(Test-Path $libDir)) { New-Item -ItemType Directory -Path $libDir -Force | Out-Null }
    $extractDir = Join-Path $libDir "imu_gesture_inferencing"

    if (Test-Path $extractDir) {
      Write-Host "  Removing old library..."
      Remove-Item -Recurse -Force $extractDir
    }

    Write-Host "  Extracting library..."
    $tempDir = Join-Path $env:TEMP "ei_extract_$(Get-Random)"
    Expand-Archive -Path $zipPath -DestinationPath $tempDir
    $subItems = Get-ChildItem $tempDir
    if ($subItems.Count -eq 1 -and (Test-Path (Join-Path $subItems[0].FullName "src"))) {
      New-Item -ItemType Directory -Path $extractDir -Force | Out-Null
      Move-Item -Path (Join-Path $subItems[0].FullName "*") -Destination $extractDir -Force
      Remove-Item -Recurse -Force $tempDir
    } else {
      Remove-Item -Recurse -Force $tempDir
      Expand-Archive -Path $zipPath -DestinationPath $extractDir
    }

    if (Test-Path (Join-Path $extractDir "src\imu_gesture_inferencing.h")) {
      Write-Host "  Library installed: $extractDir" -ForegroundColor Green
    } else {
      Write-Host "  WARNING: Check library structure" -ForegroundColor Yellow
      Get-ChildItem $extractDir -Recurse -Depth 2 | ForEach-Object { Write-Host "    $($_.FullName)" }
    }
  }

  Write-Host ""
  Write-Host "=== DONE ===" -ForegroundColor Magenta
}
