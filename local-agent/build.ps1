# Native-Windows build of a MarauderBox board (no WSL). Mirrors scripts/build.sh.
# Usage:  powershell -ExecutionPolicy Bypass -File local-agent\build.ps1 V8
#   Board = PANCAKE | V8 | MINI_V3 | WS_C5_35 | TDONGLE_C5   (default V8)
# Output: flashable bins copied to C:\marauderbox-bins
param([string]$Board = "V8", [string]$OutDir = "C:\marauderbox-bins")
$ErrorActionPreference = "Stop"

# locate arduino-cli
$cli = "C:\arduino-cli\arduino-cli.exe"
if (!(Test-Path $cli)) {
  $f = Get-Command arduino-cli -ErrorAction SilentlyContinue
  if ($f) { $cli = $f.Source } else { Write-Error "arduino-cli not found. Run setup-windows.ps1 first."; exit 1 }
}

# repo root = parent of this script's folder (local-agent)
$proj   = Split-Path -Parent $PSScriptRoot
$sketch = Join-Path $proj "firmware\Marauder"
$libsrc = Join-Path $proj "libraries"
$build  = Join-Path $proj "build\$Board"
$cache  = Join-Path $build "cache"

# board -> FQBN / define / TFT User_Setup
switch ($Board) {
  "PANCAKE"    { $flag="MARAUDER_PANCAKE";     $tft="User_Setup_marauder_pancake.h"; $fqbn="esp32:esp32:esp32c5:FlashSize=8M,PartitionScheme=default_8MB,PSRAM=enabled" }
  "V8"         { $flag="MARAUDER_V8";          $tft="User_Setup_marauder_v8.h";      $fqbn="esp32:esp32:esp32c5:FlashSize=8M,PartitionScheme=default_8MB,PSRAM=enabled" }
  "WS_C5_35"   { $flag="MARAUDER_WS_C5_35";    $tft="User_Setup_ws_c5_35.h";         $fqbn="esp32:esp32:esp32c5:FlashSize=8M,PartitionScheme=default_8MB,PSRAM=enabled" }
  "MINI_V3"    { $flag="MARAUDER_MINI_V3";     $tft="User_Setup_marauder_mini_v3.h"; $fqbn="esp32:esp32:esp32c5:FlashSize=8M,PartitionScheme=default_8MB,PSRAM=enabled" }
  "TDONGLE_C5" { $flag="MARAUDER_T_DONGLE_C5"; $tft="User_Setup_t_dongle_c5.h";      $fqbn="esp32:esp32:esp32c5:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=enabled,CDCOnBoot=cdc" }
  default { Write-Error "Unknown board '$Board'. Use PANCAKE|V8|MINI_V3|WS_C5_35|TDONGLE_C5"; exit 2 }
}

# require ESP32 core 3.3.4
$core = & $cli core list | Select-String "esp32:esp32"
if (-not $core -or ($core -notmatch "3\.3\.4")) { Write-Error "ESP32 core 3.3.4 not installed. Run setup-windows.ps1."; exit 1 }

# stage libraries with exactly one active TFT User_Setup
New-Item -ItemType Directory -Force -Path $build,$cache | Out-Null
$stage = Join-Path $build "libs"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force -Path $stage | Out-Null
Copy-Item -Recurse -Force (Join-Path $libsrc "*") $stage
$sel = Join-Path $stage "TFT_eSPI\User_Setup_Select.h"
$txt = Get-Content $sel -Raw
$txt = [regex]::Replace($txt, '(?m)^\s*#include <(User_Setup_[A-Za-z0-9_]+\.h)>', '//#include <$1>')
$txt = $txt -replace [regex]::Escape("//#include <$tft>"), "#include <$tft>"
Set-Content -Path $sel -Value $txt -NoNewline
Write-Host "Active TFT setup: $tft"

# compile
& $cli compile `
  --warnings none `
  --fqbn $fqbn `
  --libraries $stage `
  --build-path $cache `
  --build-property "compiler.cpp.extra_flags=-D$flag" `
  --build-property "compiler.c.extra_flags=-D$flag" `
  --build-property "compiler.c.elf.extra_flags=-Wl,-zmuldefs" `
  --output-dir $build `
  $sketch
if ($LASTEXITCODE -ne 0) { Write-Error "Build failed."; exit 1 }

# copy flashable bins out
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
Copy-Item -Force (Join-Path $build "Marauder.ino.bin")        (Join-Path $OutDir "MarauderBox-$Board-OTA.bin")
Copy-Item -Force (Join-Path $build "Marauder.ino.merged.bin") (Join-Path $OutDir "MarauderBox-$Board-FULL.bin")

# verify app magic (0xE9 = 233)
$fsr = [System.IO.File]::OpenRead((Join-Path $build "Marauder.ino.bin"))
$b0 = $fsr.ReadByte(); $fsr.Close()

Write-Host ""
Write-Host "BUILD OK. Flashable bins in $OutDir :"
Write-Host "  MarauderBox-$Board-OTA.bin   (app-only, for the on-device/web updater)"
Write-Host "  MarauderBox-$Board-FULL.bin  (whole-chip, flash at 0x0)"
Write-Host ("OTA first byte (want 233 = 0xE9): {0}" -f $b0)
