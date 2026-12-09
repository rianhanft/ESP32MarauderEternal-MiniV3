#!/usr/bin/env bash
# Build a MarauderBox board and drop the flashable bins into a folder you can
# reach from Windows, so you can flash them with your usual tool.
#
# Usage:  bash local-agent/make-bin.sh <BOARD> [OUTDIR]
#   BOARD  = PANCAKE | V8 | MINI_V3 | WS_C5_35 | TDONGLE_C5   (default V8)
#   OUTDIR = where to copy the bins (default: /mnt/c/marauderbox-bins,
#            which is C:\marauderbox-bins on Windows when run under WSL)
set -euo pipefail

BOARD="${1:-V8}"
OUTDIR="${2:-/mnt/c/marauderbox-bins}"
BDIR="build/$(echo "$BOARD" | tr '[:upper:]' '[:lower:]')"
export PATH="$HOME/.local/bin:$PATH"

if [ ! -f scripts/build.sh ]; then
  echo "Run this from the ESP32MarauderEternal-MiniV3 repo root." >&2; exit 1
fi

scripts/build.sh "$BOARD" "$BDIR"

mkdir -p "$OUTDIR"
cp "$BDIR/Marauder.ino.bin"        "$OUTDIR/MarauderBox-${BOARD}-OTA.bin"
cp "$BDIR/Marauder.ino.merged.bin" "$OUTDIR/MarauderBox-${BOARD}-FULL.bin"

echo
echo "Flashable bins copied to: $OUTDIR"
echo "  OTA  (app-only, for the on-device/web updater): MarauderBox-${BOARD}-OTA.bin"
echo "  FULL (whole-chip, flash at 0x0):                MarauderBox-${BOARD}-FULL.bin"
echo -n "OTA image first byte (must be e9): "
head -c1 "$BDIR/Marauder.ino.bin" | od -An -tx1 | tr -d ' '; echo
