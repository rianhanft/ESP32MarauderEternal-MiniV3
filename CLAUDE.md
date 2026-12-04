# MarauderBox firmware — working notes for Claude

Fork of **ESP32 Marauder Eternal** retargeted to the **ESP32-C5**. One shared
source tree builds three boards that differ only by `#ifdef` board flags:
**Mini V3**, **V8**, and the **LilyGo T-Dongle C5**.

## How the user (Rian) works — READ THIS FIRST

Rian owns the real hardware and flashes every build himself. **The deliverable
is a compiled `.bin`, not source files.** When a feature is done:

1. Build the firmware per board (below).
2. **Send him the bin(s)** with `SendUserFile`. He flashes two forms:
   - **Full merged image** — whole-chip image flashed at `0x0` via esptool / the
     web flasher (a clean install; this is what he calls the "MarauderBox bin").
   - **OTA update bin** — app-only image pushed through the device's on-screen /
     web updater.
   Default to building **both** unless he says otherwise.

Do not stop at "here are the source files." Source is an intermediate step; the
bin is the product.

## Build

Toolchain is **not** preinstalled in cloud sessions, and **GitHub Actions is
OFF on this fork** (nothing auto-builds). Install and build locally:

```bash
# arduino-cli — download the binary, do NOT pipe a script into a shell
curl -fsSL -o /tmp/acli.tgz \
  https://downloads.arduino.cc/arduino-cli/arduino-cli_latest_Linux_64bit.tar.gz
tar -xzf /tmp/acli.tgz -C ~/.local/bin arduino-cli    # ensure ~/.local/bin on PATH

# ESP32 Arduino core 3.3.4 (large download)
arduino-cli config init --overwrite
arduino-cli config add board_manager.additional_urls \
  https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index
arduino-cli core install esp32:esp32@3.3.4

# build a board -> BUILD_DIR
scripts/build.sh MINI_V3    build/mini_v3
scripts/build.sh V8         build/v8
scripts/build.sh TDONGLE_C5 build/tdongle
```

`scripts/build.sh <BOARD> [BUILD_DIR]`, BOARD ∈
`PANCAKE | V8 | MINI_V3 | WS_C5_35 | TDONGLE_C5`. Each build writes:

- `build/<dir>/Marauder.ino.merged.bin` — **full image, flash at `0x0`**
- `build/<dir>/Marauder.ino.bin` — **app-only, for OTA update**
- plus `.bootloader.bin` / `.partitions.bin` / `.boot_app0.bin`

V8 has panel/touch variants in `release/merged/` (`update_v8_320x480`,
`update_v8_touchcs3/9`); `build.sh V8` builds the standard panel. Ask which
panel if his V8 is non-standard.

### Gotchas

- The sketch is `firmware/Marauder/Marauder.ino` (output basename
  `Marauder.ino.*`). `scripts/package_release.py` and
  `.github/workflows/build-firmware.yml` still reference an old `MarauderEternal`
  name and will not match the tree — **use `scripts/build.sh` directly**, not
  `package_release.py`.
- `curl | sh` installs are blocked by the sandbox; download binaries and run
  them instead.

## Git

- Working branch: **`mini-stable-1.2.4`** (not a default branch). A Stop hook
  requires a clean tree, so commit + push changes.
- Commit/PR attribution trailers are provided per-session by the harness; end
  commit messages with the Co-Authored-By / Claude-Session lines it gives.

## Feature lineage (WiFiCameraDetector)

`firmware/Marauder/WiFiCameraDetector.{h,cpp}` is a receive-only device
fingerprinter feeding a deauth picker. Device classes: **Camera, Doorbell,
BabyMonitor, Listening (smart speakers), Tv**. Menus in `MenuFunctions.cpp`
(NYANBOX_ATTACKS / NYANBOX_SNIFFERS); deauth TX in `WiFiScan.cpp`.

- Class is set by OUI (`CAMERA_OUIS` table) and/or SSID signature (`classify()`).
- Only vendors with clean, dedicated OUIs are matched by MAC. Shared-OUI makers
  (Amazon, Google, Apple) are detected by SSID signature only, never by blanket
  OUI, to avoid knocking unrelated devices (Fire TV, Kindle, Chromecast, Pixel)
  offline.
- Deauth scope selector: this device / all-of-brand / this AP / **all found
  (cross-AP sweep)**.
- **Baby monitors are never a deauth target** (removed at the user's request).
  Baby-classed devices are still detected but actively excluded from every
  deauth plan: `classPasses` keeps them out of the picker and `addDetectionToPlan`
  / `buildApScopePlan` drop them. Do **not** re-add a baby-monitor deauth path.
