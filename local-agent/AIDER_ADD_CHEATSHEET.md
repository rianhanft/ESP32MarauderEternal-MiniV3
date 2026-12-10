# Aider `/add` cheat sheet — MarauderBox

The model only knows what it can SEE. Before asking for a change, `/add` the files
that change touches **plus the header that declares what you're calling**, so it
works off your real code instead of its 2024 memory (that's what stops it inventing
functions like `detectProjectors()`).

Paths are relative to the repo root (`C:\MarauderBox`), so copy the lines as-is.

---

## The golden rule
1. `/add` the files for your task (below).
2. Almost always also add `configs.h` — it holds the `#define`s, board flags, and `MARAUDER_VERSION`.
3. Tell it plainly: **"Use only the functions defined in these files. Do not invent new ones."**
4. If it still references something unknown → you didn't add the file that defines it. Add it and retry.

---

## Task → files to `/add`

### Add or change a MENU item (sniffers / attacks / scanners screens)
```
/add firmware/Marauder/MenuFunctions.cpp firmware/Marauder/MenuFunctions.h
```
…plus the file that defines the action it should call (usually one of):
`firmware/Marauder/WiFiScan.cpp`  or  `firmware/Marauder/WiFiCameraDetector.cpp`

### Change WiFi SCANNING or an ATTACK (deauth, beacon, probe, EAPOL capture)
```
/add firmware/Marauder/WiFiScan.cpp firmware/Marauder/WiFiScan.h firmware/Marauder/configs.h
```

### Device DETECTION / fingerprinting (camera/doorbell/TV classes, OUI tables, the deauth picker)
```
/add firmware/Marauder/WiFiCameraDetector.cpp firmware/Marauder/WiFiCameraDetector.h
```
Add `firmware/Marauder/WiFiScan.cpp` too if the change also fires frames.

### Drone REMOTE ID (detect / decode — receive-only)
```
/add firmware/Marauder/DroneRemoteID.cpp firmware/Marauder/RemoteIdDecoder.cpp firmware/Marauder/RemoteIdModel.cpp firmware/Marauder/WiFiScanRemoteId.h
```
Add `firmware/Marauder/DroneTracking.cpp` if it touches the tracking/list view.

### VERSION bump (three places — miss one and the screen lies)
```
/add firmware/Marauder/configs.h firmware/Marauder/Display.cpp firmware/Marauder/TDongleDisplay.cpp
```
- `configs.h` → `#define MARAUDER_VERSION "..."`
- `Display.cpp` → the hard-coded `"1.3.2"` string
- `TDongleDisplay.cpp` → the T-Dongle's hard-coded version

### DISPLAY / UI / screen layout / drawing
```
/add firmware/Marauder/Display.cpp firmware/Marauder/Display.h
```
Add `firmware/Marauder/TDongleDisplay.cpp` or `firmware/Marauder/PoomDisplay.cpp` only if it's that board's screen.

### Board CONFIG / pins / feature flags / #defines
```
/add firmware/Marauder/configs.h
```

### SD card / PCAP capture / buffering
```
/add firmware/Marauder/Buffer.cpp firmware/Marauder/SDInterface.cpp
```

### Serial COMMAND-LINE interface
```
/add firmware/Marauder/CommandLine.cpp firmware/Marauder/CommandLine.h
```

### CSI motion sensing
```
/add firmware/Marauder/CsiMotionMonitor.cpp firmware/Marauder/CsiMotionModel.cpp
```

### BLE device detection
```
/add firmware/Marauder/BLEDeviceDetectors.cpp firmware/Marauder/BLECompanyIdentifiers.cpp
```

### Settings / saved preferences
```
/add firmware/Marauder/settings.cpp
```

### GPS
```
/add firmware/Marauder/GpsInterface.cpp
```

---

## Handy Aider commands
- `/add <file>` — show the model a real file (do this FIRST, every task)
- `/drop <file>` — remove a file from context when it's not needed (keeps context small = faster on your 3060)
- `/ask <question>` — ask WITHOUT editing (use for "what could we add?")
- `/undo` — roll back the last edit it applied
- `/diff` — see what it changed
- `/clear` — wipe chat history if it's gone off the rails
- `Ctrl+C` — stop a runaway reply

Keep the added-file set small and relevant — a 14B on a 12 GB card slows down if you
stuff the whole repo in. Add what the task needs, `/drop` the rest.
