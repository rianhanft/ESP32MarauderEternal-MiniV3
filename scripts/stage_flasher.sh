#!/usr/bin/env bash
# Refresh the GitHub Pages web flasher (docs/firmware/*) from local builds.
#
# GitHub Actions is OFF on this fork, so the flasher bins are committed, not
# built in CI. After you rebuild firmware locally, run this to copy the four
# flash parts per board into docs/firmware/, then commit + push. GitHub Pages
# serves them same-origin (no CORS).
#
# Usage:
#   scripts/build.sh V8         build/v8
#   scripts/build.sh MINI_V3    build/mini_v3
#   scripts/stage_flasher.sh                  # uses build/v8 + build/mini_v3
#   scripts/stage_flasher.sh <v8_dir> <miniv3_dir>
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
V8_DIR="${1:-$ROOT/build/v8}"
MINI_DIR="${2:-$ROOT/build/mini_v3}"

# boot_app0.bin is a fixed file shipped with the ESP32 Arduino core (the OTA
# data initializer), not emitted into the build dir. Locate it in the core.
BOOT_APP0="$(find "$HOME/.arduino15" -path '*tools/partitions/boot_app0.bin' 2>/dev/null | head -1 || true)"
if [[ -z "$BOOT_APP0" ]]; then
  echo "ERROR: boot_app0.bin not found under ~/.arduino15 (is the esp32 core installed?)" >&2
  exit 1
fi

stage() {  # <build_dir> <dest_subdir>
  local src="$1" dest="$ROOT/docs/firmware/$2"
  for f in Marauder.ino.bootloader.bin Marauder.ino.partitions.bin Marauder.ino.bin; do
    [[ -f "$src/$f" ]] || { echo "ERROR: missing $src/$f (build $2 first)" >&2; exit 1; }
  done
  mkdir -p "$dest"
  cp "$src/Marauder.ino.bootloader.bin" "$dest/bootloader.bin"   # -> 0x2000
  cp "$src/Marauder.ino.partitions.bin" "$dest/partitions.bin"   # -> 0x8000
  cp "$BOOT_APP0"                        "$dest/boot_app0.bin"    # -> 0xe000
  cp "$src/Marauder.ino.bin"             "$dest/firmware.bin"     # -> 0x10000
  echo "staged $2:"
  ls -la "$dest"/*.bin | awk '{printf "  %8d  %s\n", $5, $NF}'
}

stage "$V8_DIR"   v8
stage "$MINI_DIR" miniv3
echo "Done. Bump the \"version\" in docs/manifest-*.json if needed, then commit + push docs/."
