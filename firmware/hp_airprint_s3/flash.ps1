param(
  [string]$Port = "",
  [string]$Cli = "",
  [switch]$UploadOnly,
  [switch]$ExportBin
)

$ErrorActionPreference = "Stop"
$fqbn = "esp32:esp32:esp32s3:USBMode=default,CDCOnBoot=default,PartitionScheme=min_spiffs,PSRAM=opi"
$dir = Split-Path -Parent $MyInvocation.MyCommand.Path

if (-not $Cli) {
  $cmd = Get-Command "arduino-cli" -ErrorAction SilentlyContinue
  if ($cmd) {
    $Cli = $cmd.Source
  } elseif (Test-Path "$env:USERPROFILE\Desktop\arduino-cli\arduino-cli.exe") {
    $Cli = "$env:USERPROFILE\Desktop\arduino-cli\arduino-cli.exe"
  }
}

if (-not $Cli -or -not (Test-Path $Cli)) {
  Write-Host "arduino-cli not found in PATH. Install arduino-cli or pass -Cli <path-to-arduino-cli.exe>" -ForegroundColor Red
  exit 1
}

if ($ExportBin) {
  $outDir = Join-Path $dir "build"
  Write-Host "Compiling & exporting OTA binary to $outDir..." -ForegroundColor Cyan
  & $Cli compile --fqbn $fqbn --output-dir "$outDir" "$dir"
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
  $binPath = Join-Path $outDir "hp_airprint_s3.ino.bin"
  if (Test-Path $binPath) {
    $sizeKb = [math]::Round((Get-Item $binPath).Length / 1024, 1)
    Write-Host "OTA binary ready: $binPath ($sizeKb KB)" -ForegroundColor Green
    Write-Host "Upload this .ino.bin file in Web UI -> Settings -> Firmware Update (OTA)." -ForegroundColor Cyan
  }
  if (-not $Port) { exit 0 }
}

if (-not $Port) {
  $ports = Get-PnpDevice -Class Ports -Status OK -ErrorAction SilentlyContinue |
           Where-Object { $_.FriendlyName -match '\(COM\d+\)' }
  if ($ports) {
    Write-Host "Available COM ports:" -ForegroundColor Cyan
    $ports | ForEach-Object { Write-Host "  - $($_.FriendlyName)" }
    if ($ports.Count -eq 1 -and $ports[0].FriendlyName -match '\((COM\d+)\)') {
      $Port = $Matches[1]
    } elseif ($ports -is [System.Management.Automation.PSObject] -and $ports.FriendlyName -match '\((COM\d+)\)') {
      $Port = $Matches[1]
    }
  }
}

if (-not $Port) {
  Write-Host "Could not auto-detect COM port. Run with explicit port:" -ForegroundColor Yellow
  Write-Host "  .\flash.ps1 -Port COM9"
  exit 1
}

if (-not $UploadOnly) {
  Write-Host "Compiling hp_airprint_s3..." -ForegroundColor Cyan
  & $Cli compile --fqbn $fqbn "$dir"
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "Uploading hp_airprint_s3 to $Port..." -ForegroundColor Green
& $Cli upload --fqbn $fqbn --port $Port "$dir"
if ($LASTEXITCODE -eq 0) {
  Write-Host "Done! Connect to Wi-Fi 'HP-AirPrint-Setup' (http://192.168.4.1/) or open Serial Monitor @ 115200 baud." -ForegroundColor Green
}
