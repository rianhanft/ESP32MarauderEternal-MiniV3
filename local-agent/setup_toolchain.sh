#!/usr/bin/env bash
# One-shot toolchain setup for building MarauderBox .bin files locally.
# Linux x86_64. Run from the repo root (where scripts/build.sh lives).
# Needs network ONCE for the downloads; after that builds work offline.
set -euo pipefail

if [ ! -f scripts/build.sh ]; then
  echo "ERROR: run this from the MarauderBox repo root (scripts/build.sh not found)."
  exit 1
fi

# 1) arduino-cli (download the binary; do NOT pipe a script into a shell)
mkdir -p "$HOME/.local/bin"
if ! command -v arduino-cli >/dev/null 2>&1; then
  echo ">> installing arduino-cli"
  curl -fsSL -o /tmp/acli.tgz \
    https://downloads.arduino.cc/arduino-cli/arduino-cli_latest_Linux_64bit.tar.gz
  tar -xzf /tmp/acli.tgz -C "$HOME/.local/bin" arduino-cli
fi
export PATH="$HOME/.local/bin:$PATH"
arduino-cli version

# 2) ESP32 Arduino core 3.3.4 (large download, one time)
echo ">> installing esp32:esp32@3.3.4 (large, one time)"
arduino-cli config init --overwrite
arduino-cli config add board_manager.additional_urls \
  https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index
arduino-cli core install esp32:esp32@3.3.4

# 3) test build to prove the loop works
echo ">> test build (V8)"
scripts/build.sh V8 build/v8

# 4) verify the app image magic byte (must be e9)
echo -n ">> app image first byte (want e9): "
head -c1 build/v8/Marauder.ino.bin | od -An -tx1 | tr -d ' '

echo
echo "OK. Add 'export PATH=\$HOME/.local/bin:\$PATH' to your shell profile."
echo "Flashable outputs:"
echo "  build/v8/Marauder.ino.merged.bin  (full image, flash at 0x0)"
echo "  build/v8/Marauder.ino.bin         (app-only, for the OTA/web updater)"
