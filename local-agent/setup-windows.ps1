# Native-Windows build toolchain for MarauderBox (no WSL).
# Downloads arduino-cli for Windows and installs ESP32 Arduino core 3.3.4.
# Run once (needs internet, ~2.5 GB download):
#   powershell -ExecutionPolicy Bypass -File local-agent\setup-windows.ps1
$ErrorActionPreference = "Stop"

$dir = "C:\arduino-cli"
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$zip = Join-Path $env:TEMP "arduino-cli.zip"

Write-Host ">> Downloading arduino-cli for Windows..."
Invoke-WebRequest "https://downloads.arduino.cc/arduino-cli/arduino-cli_latest_Windows_64bit.zip" -OutFile $zip
Expand-Archive -Force $zip $dir
$cli = Join-Path $dir "arduino-cli.exe"
& $cli version

Write-Host ">> Installing ESP32 core 3.3.4 (large, one time)..."
& $cli config init --overwrite
& $cli config add board_manager.additional_urls https://espressif.github.io/arduino-esp32/package_esp32_index.json
& $cli core update-index
& $cli core install esp32:esp32@3.3.4

Write-Host ""
Write-Host "Toolchain ready. arduino-cli is at $cli"
Write-Host "Now build with:  powershell -ExecutionPolicy Bypass -File local-agent\build.ps1 V8"
