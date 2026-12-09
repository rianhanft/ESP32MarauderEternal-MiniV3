# MarauderBox — Build & Project Brief (handoff for another AI model)

Paste this whole file to the other model as the project's ground truth. The
**repository is the source of truth**; when in doubt, have the model read the
actual files named below rather than guess.

---

## 0. What to tell the model first (the framing)

> You are helping maintain **MarauderBox**, a fork of **ESP32 Marauder Eternal**
> retargeted to the **ESP32-C5** (dual-band 2.4 + 5 GHz). One shared Arduino
> source tree builds several boards that differ only by `#ifdef` board flags.
> The deliverable is always a compiled `.bin`, not source files. Build with
> arduino-cli (ESP32 Arduino core 3.3.4) via `scripts/build.sh`. Honor the hard
> rules in section 9. Read the files in section 3 before changing behavior.

---

## 1. What it is

- Fork of **ESP32 Marauder Eternal**, retargeted to **ESP32-C5**.
- Dual-band: 2.4 GHz **and** 5 GHz (the C5 is 2.4+5 GHz; it is **not** 6 GHz).
- One source tree → multiple boards via board `#define`s:
  - **Mini V3**, **V8** (Pancake-class, ST7796 320x480, touch), **LilyGo T-Dongle C5**,
    plus Pancake / WS_C5_35 variants.
- UI is the classic Marauder menu (colored rounded-rect buttons, status bar),
  with a consolidated **"MarauderBox"** section added to the main menu.
- Current version: **1.3.1**.

## 2. Repo, branch, git

- Repo: `rianhanft/ESP32MarauderEternal-MiniV3`
- Working branch: **`mini-stable-1.2.4`** (NOT a default branch). Commit + push
  changes — a Stop hook requires a clean tree.
- End commit messages with whatever attribution trailers the environment
  provides (Co-Authored-By / session link).

## 3. Source layout (read these first)

All firmware lives in `firmware/Marauder/`:

- `Marauder.ino` — sketch entry (output basename is `Marauder.ino.*`).
- `configs.h` — **board definitions**, screen dimensions, color index macros
  (`TFTRED`, `TFTCYAN`, …), `DUAL_BAND_CHANNELS`, feature toggles.
- `WiFiScan.{h,cpp}` — the radio: all scan/attack modes, deauth TX, the camera
  deauth execution loops, status screens. (Large file.)
- `WiFiCameraDetector.{h,cpp}` — passive device fingerprinter + deauth target
  picker (the heart of the MarauderBox feature set).
- `MenuFunctions.cpp` — all menus, including the NyanBox/MarauderBox menus
  (`MenuBuildKind::NYANBOX_ROOT / NYANBOX_SNIFFERS / NYANBOX_ATTACKS / NYANBOX_BLE`).
- `Display.cpp`, `TDongleDisplay.cpp` — splash/boot screen + rendering; hold the
  on-screen **version literals**.
- `CatLogo.h` — the cat-in-a-box boot logo as a 1-bit bitmap
  (`CAT_LOGO_WIDTH 111`, `CAT_LOGO_HEIGHT 128`, MSB-first, 1792 bytes).
- Other feature files: `WirelessDeviceScout.cpp`, `DroneRemoteID.cpp`,
  `BLEDeviceDetectors.cpp`, `CsiMotionMonitor.cpp`, `EvilPortal.cpp`,
  `lang_var.h` (e.g. `text09 = "Back"`).

## 4. Toolchain & build

Toolchain is NOT preinstalled in fresh environments; GitHub Actions is OFF on
this fork (nothing auto-builds). Install locally:

```bash
# arduino-cli (download the binary; do NOT pipe a script into a shell)
curl -fsSL -o /tmp/acli.tgz \
  https://downloads.arduino.cc/arduino-cli/arduino-cli_latest_Linux_64bit.tar.gz
tar -xzf /tmp/acli.tgz -C ~/.local/bin arduino-cli   # ensure ~/.local/bin on PATH

# ESP32 Arduino core 3.3.4 (large download)
arduino-cli config init --overwrite
arduino-cli config add board_manager.additional_urls \
  https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index
arduino-cli core install esp32:esp32@3.3.4
```

Build a board:

```bash
scripts/build.sh <BOARD> [BUILD_DIR]
# BOARD in: PANCAKE | V8 | MINI_V3 | WS_C5_35 | TDONGLE_C5
scripts/build.sh V8       build/v8
scripts/build.sh MINI_V3  build/mini_v3
```

Each build writes into `BUILD_DIR`:
- `Marauder.ino.merged.bin` — **full whole-chip image, flash at 0x0** (8 MB,
  0xFF-padded; this is the clean-install image).
- `Marauder.ino.bin` — **app-only image** (0xE9 magic at byte 0), for the device
  OTA/web updater.
- `Marauder.ino.bootloader.bin`, `Marauder.ino.partitions.bin`.

Gotchas:
- Use `scripts/build.sh` directly. `scripts/package_release.py` and the old
  `build-firmware.yml` reference a stale `MarauderEternal` basename and will not
  match the tree.
- `boot_app0.bin` is NOT emitted by the build; it's a fixed core file at
  `…/packages/esp32/hardware/esp32/3.3.4/tools/partitions/boot_app0.bin` (8192 B).
- `curl | sh` installs are blocked in the sandbox — download binaries and run them.

## 5. Flashing (ESP32-C5 offsets)

Two forms:
- **Full merged image** (`Marauder.ino.merged.bin`) → flash at **0x0** via esptool
  or the web flasher (clean install).
- **OTA app-only** (`Marauder.ino.bin`) → pushed through the device's on-screen /
  web updater. (In practice this project's owner flashes the **OTA/app-only**
  image; a validator that checks for an ESP *application* image rejects the merged
  one, since the merged image starts with 0xFF padding, not the 0xE9 app magic.)

ESP32-C5 flash offsets (note bootloader is **0x2000**, not 0x1000):
| part | offset (hex) | offset (dec) |
|------|------|------|
| bootloader | 0x2000 | 8192 |
| partitions | 0x8000 | 32768 |
| boot_app0 (otadata) | 0xE000 | 57344 |
| app / firmware | 0x10000 | 65536 |

Web flasher lives in `docs/` (GitHub Pages, esp-web-tools): `index.html`,
`manifest-v8.json`, `manifest-miniv3.json` (`chipFamily: "ESP32-C5"`, 4 parts with
**decimal** offsets), and `docs/firmware/{v8,miniv3}/*.bin`. `scripts/stage_flasher.sh`
copies built parts into `docs/firmware/`. Enable via repo Settings → Pages → `/docs`.

## 6. Board / display configs (from configs.h)

- **V8**: ST7796, **320x480**, FT6336 touch.
- **Mini V3 / Pancake (240x320 branch)**: `SCREEN_ORIENTATION 1`,
  `TFT_WIDTH 240`, `TFT_HEIGHT 320`.
- **T-Dongle C5**: ST7735, **160x80**, landscape; TFT shares the SPI bus with the
  SD card — a full `tft.init()` re-runs `SPI.begin()` and crashes the dongle, so
  use a light restore (`setRotation` + `clearScreen`) on attack-exit paths.
- Color macros in configs.h are small integer indices (`TFTRED 4`, `TFTCYAN 2`, …)
  mapped to RGB565 in the display layer.

## 7. The MarauderBox feature set (NyanBox menus, in MenuFunctions.cpp)

Main menu adds **MarauderBox** → three sub-areas:

**Sniffers** (`NYANBOX_SNIFFERS`, all passive / receive-only):
Device Scout, Jam Detector, Camera Detect, Listening Devices, Smart TVs,
Amazon Devices, Projectors, Drone Remote ID, Remote ID Scan, Remote ID Devices,
Remote ID Exports, **All Devices** (fingerprint-free, see §8).

**Attacks** (`NYANBOX_ATTACKS`): Deauth All Cameras, Deauth Doorbells,
Deauth Listening, Deauth TVs, Deauth Amazon, Deauth Projectors,
**Deauth Any Device** (fingerprint-free), Drone Spoof, Drone Spoof (SD = offline
replay of `/remoteid_spoof.txt`).

**BLE Detectors** (`NYANBOX_BLE`): Meshtastic, MeshCore, SmartTag, Tile, Axon,
MarauderBox sniff.

**Scanners** live under the standard **WiFi** menu (`WIFI_SCANNER`): Ping, ARP,
Port Scan All, SSH, Telnet, SMTP, DNS, HTTP, HTTPS, RDP.

## 8. WiFiCameraDetector design (the fingerprinter)

- **Passive only** — promiscuous RX, channel-hopping; never associates, never
  transmits during detection. A device must be **actively transmitting** to be
  heard.
- Identifies by: **OUI tables** (`CAMERA_OUIS`, vendor → class) and **SSID
  signatures** (`vendorFromSsid` / `classify`). Only clean, dedicated OUIs are
  matched by MAC; shared-OUI makers (Amazon/Google/Apple) are matched by SSID
  signature, except Amazon which has a large dedicated OUI set mapped to the
  neutral `Other` class (reached only by the vendor-scoped Amazon mode).
- `DeviceClass`: Camera, Doorbell, BabyMonitor, Listening, Tv, Other, Projector.
- `DeviceClassFilter` (menu scope): `FILTER_CAMERAS_ALL, FILTER_DOORBELL,
  FILTER_BABY (retired), FILTER_LISTENING, FILTER_TV, FILTER_AMAZON,
  FILTER_PROJECTOR, FILTER_ALL`.
- **FILTER_ALL ("Any Device")** — fingerprint-free fallback: records EVERY
  client↔AP pairing regardless of vendor (vendor shows as "Device"), so a
  randomized-MAC Fire TV / camera can still be picked. Rows are labeled by the
  AP's network name. Scope is capped to this-device / this-AP in this mode.
- Target selection builds a `DeauthTarget` of `DeauthLink{ camera[6], bssid[6],
  destination[6], channel, ssid[20], tx counts }`. Scopes: this-device (follow),
  all-of-brand, this-AP (broadcast), all-found (cross-AP sweep).
- **AP resolution**: a beacon-sourced AP table (built from every beacon /
  probe-response, keyed by BSSID, channel taken from the **DS Parameter Set**)
  lets each client be pinned to its AP's **real** channel + network name. This is
  critical — see §10 fix #2.

## 9. HARD RULES (never violate)

- **Baby monitors are NEVER a deauth target.** They are still detected/classified
  but excluded from every deauth plan (`classPasses` hides them, and
  `addDetectionToPlan` / `buildApScopePlan` drop any baby-classed device). Do not
  re-add a baby-monitor deauth path. Holds in FILTER_ALL too.
- **No drone in-flight takeover / no deauth of a drone's control link.** Drone
  Remote ID is detect + replay-spoof of a *captured identity* only.
- **No RF jamming of proprietary / non-Wi-Fi bands.**
- Everything is **authorized-use only** (own networks/devices or explicit
  permission). Keep the "use only on networks/devices you own or are authorized to
  test" framing in docs/releases.

## 10. Deauth pipeline + the fixes made (so the model has context)

Deauth TX primitive (shared): `esp_wifi_80211_tx(WIFI_IF_AP, frame, 26, false)`
with a deauth frame template; stock broadcast deauth uses dst
`FF:FF:FF:FF:FF:FF`, addr2/3 = AP BSSID. `sendDeauthFrame(bssid, channel, mac,
switch_channel=true)` re-asserts the AP channel **per frame** (on the C5 softAP
the beacon can pull the radio back off-channel between frames).

Scan modes (WiFiScan.cpp): `WIFI_ATTACK_DEAUTH` (broadcast per selected AP),
`WIFI_ATTACK_DEAUTH_TARGETED` (per selected station), `WIFI_ATTACK_CAMERA_DEAUTH`
(round-robins `DeauthLink`s), `WIFI_ATTACK_CAMERA_FOLLOW` (single-MAC lockdown:
sniff-and-inject, chases the target across APs/bands, broadcast-assisted).

Fixes already landed this cycle (v1.3.1):
1. **5 GHz discovery** — needs `esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO)` under
   `#if defined(SOC_WIFI_SUPPORT_5G) && SOC_WIFI_SUPPORT_5G`; without it
   `esp_wifi_set_channel()` to ch 36+ fails silently. Detector sweeps a dual-band
   `SCAN_CHANNELS` table.
2. **Per-device deauth that dropped nothing** — two root causes, both fixed:
   (a) wrong channel: the passive detector stored the hop channel (2.4 GHz
   overlap leakage), so deauths fired off-channel → now each target is pinned to
   its AP's authoritative channel from the beacon DS Parameter Set (beacon AP
   table + `resolveApLinks`); (b) unicast-only: `sendCameraDeauthFrame` now also
   sends the **broadcast-to-AP** burst that stock/targeted deauth rely on.
3. **UI** — deauth/preflight/detail screens show the **network name** (from the AP
   table) instead of a bare BSSID.
4. **DFS**: 5 GHz DFS channels (52–144) are deliberately **left out** of the
   passive sweep (receiving there is legal, but it ~doubled scan time and did not
   surface the owner's gear, which avoids DFS). Fast sweep retained.

## 11. Known limitations (explain these; don't "fix" them blindly)

- Detection is **receive-only**: an idle device barely transmits and won't appear.
- **MAC randomization** (modern Fire TVs, phones, many IoT) makes OUI
  fingerprinting impossible — use FILTER_ALL + RSSI + the "toggle test"
  (power-cycle the device, watch its row drop/return) to identify a device.
- **PMF / 802.11w (WPA3)** makes deauth a no-op regardless of vector.
- The C5 has **no 6 GHz** radio — Wi-Fi 6E gear on 6 GHz is unreachable.

## 12. Version bump checklist

On-screen version lives in three literals — update all when bumping:
- `Display.cpp`: the POOM splash string and the main splash `version_y` string.
- `TDongleDisplay.cpp`: the splash version string.
(Current value: `1.3.1`.)

## 13. Environment gotchas

- PSRAM is used to offload bulky scan/capture data so the small internal SRAM
  stays free for `esp_wifi_init()` / softAP (routing *everything* to PSRAM broke
  the softAP; route only the per-AP list data). Detector result buffers are
  PSRAM-allocated on first use.
- Playwright (for screenshots) is preinstalled in some envs at
  `/opt/node-tools/node_modules/playwright`; use `.cjs` + `--no-sandbox`.
- Use `od -An -tx1` to inspect bin bytes (no `xxd`). Verify an app image by its
  first byte = `e9`.
