# MarauderBox Web Flasher (GitHub Pages)

Browser flasher for MarauderBox (ESP32-C5) built on
[esp-web-tools](https://esphome.github.io/esp-web-tools/). Users pick **Marauder
V8** or **Marauder Mini v3** and flash over USB (Web Serial) — no software to
install.

## One-time setup (enable the public page)

1. Push this `docs/` folder to the branch you publish from.
2. Repo **Settings → Pages**: Source = **Deploy from a branch**, Branch =
   `mini-stable-1.2.4` (or `main`), Folder = **`/docs`**. Save.
3. GitHub gives you a URL like `https://<user>.github.io/<repo>/`. That's the flasher.

Users must open it in **desktop Chrome or Edge** (Web Serial isn't in Safari),
over **https** (GitHub Pages is https, so that's covered).

## How it's wired

- `index.html` — dark UI + board selector + `<esp-web-install-button>`.
  esp-web-tools is **pinned to 10.5.2**; don't unpin it — older releases don't
  know the `ESP32-C5` chip family and fail with "Unknown chip".
- `manifest-v8.json`, `manifest-miniv3.json` — `chipFamily: "ESP32-C5"`, four
  parts, offsets in **decimal** (JSON has no `0x`): `8192 / 32768 / 57344 / 65536`
  = `0x2000 / 0x8000 / 0xe000 / 0x10000`.
- `firmware/v8/`, `firmware/miniv3/` — the four flash parts per board, served
  same-origin (no CORS):

  | file | offset | source |
  |------|--------|--------|
  | `bootloader.bin` | `0x2000` | `build/<board>/Marauder.ino.bootloader.bin` |
  | `partitions.bin` | `0x8000` | `build/<board>/Marauder.ino.partitions.bin` |
  | `boot_app0.bin`  | `0xe000` | ESP32 core `tools/partitions/boot_app0.bin` |
  | `firmware.bin`   | `0x10000`| `build/<board>/Marauder.ino.bin` (app) |

## Updating the firmware the page flashes

GitHub Actions is **off** on this fork, so the bins are committed, not built in
CI. After a new firmware build:

```bash
scripts/build.sh V8      build/v8
scripts/build.sh MINI_V3 build/mini_v3
scripts/stage_flasher.sh            # copies the 4 parts/board into docs/firmware/
# bump "version" in docs/manifest-*.json if you changed it
git add docs && git commit -m "flasher: refresh to <version>" && git push
```

(If you ever enable Actions, `.github/workflows/build-flasher.yml` does the same
on demand via **workflow_dispatch**.)
