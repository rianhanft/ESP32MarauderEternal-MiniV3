# Build a MarauderBox board AND package its flashable bins into a single .zip.
# Usage:  powershell -ExecutionPolicy Bypass -File local-agent\package.ps1 MINI_V3
#   Board = PANCAKE | V8 | MINI_V3 | WS_C5_35 | TDONGLE_C5   (default V8)
# Result: C:\marauderbox-bins\MarauderBox-<Board>-<timestamp>.zip
#         (contains the FULL + OTA bins and a README explaining each)
param([string]$Board = "V8", [string]$OutDir = "C:\marauderbox-bins")
$ErrorActionPreference = "Stop"

# 1. build it (reuses build.ps1 sitting next to this script)
$buildScript = Join-Path $PSScriptRoot "build.ps1"
& powershell -ExecutionPolicy Bypass -File $buildScript $Board $OutDir
if ($LASTEXITCODE -ne 0) { Write-Error "Build failed; nothing packaged."; exit 1 }

# 2. the artifacts build.ps1 produced for this board
$ota  = Join-Path $OutDir "MarauderBox-$Board-OTA.bin"
$full = Join-Path $OutDir "MarauderBox-$Board-FULL.bin"
foreach ($f in @($ota, $full)) {
  if (!(Test-Path $f)) { Write-Error "Expected bin not found: $f"; exit 1 }
}

# 3. stage a folder with the bins + a self-explaining README
$stamp = Get-Date -Format "yyyyMMdd-HHmm"
$work  = Join-Path $OutDir "pkg-$Board-$stamp"
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force -Path $work | Out-Null
Copy-Item -Force $ota, $full $work
@"
MarauderBox firmware  -  board $Board  -  built $stamp

MarauderBox-$Board-FULL.bin
    Whole-chip image. Flash at offset 0x0 with the web flasher
    (rianhanft.github.io/MarauderBox) or esptool. Use for a clean install.

MarauderBox-$Board-OTA.bin
    App-only image. Push through the device's on-screen / web updater.
"@ | Set-Content -Path (Join-Path $work "README.txt")

# 4. zip it
$zip = Join-Path $OutDir "MarauderBox-$Board-$stamp.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path (Join-Path $work "*") -DestinationPath $zip
Remove-Item -Recurse -Force $work

Write-Host ""
Write-Host "PACKAGED: $zip"
Write-Host "  contains MarauderBox-$Board-FULL.bin, MarauderBox-$Board-OTA.bin, README.txt"
