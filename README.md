# Pimax Dream Air SE — AMD 90 Hz Fix (`v0.1`)

A tiny, open-source, 100% reversible fix that gets **90 Hz mode working on the Pimax Dream Air SE with AMD Radeon GPUs** (RX 9070 XT, RX 7900 XTX, and other AMD GPUs on Adrenalin).

Works with both **Pimax Play** and **SteamVR / SBoys3 (`CustomHeadsetOpenVR`)**.

---

## What It Does

This project provides a small `amdlvr64.dll` proxy that sits next to Pimax Play and SteamVR and forwards everything to AMD's real driver in `Windows\System32`. It fixes two AMD-specific issues without modifying any Pimax, SteamVR, Windows, or headset firmware files:

- **Fixes the 90 Hz black screen in Pimax Play:** Due to a tiny rounding mismatch between the Dream Air SE's EDID and AMD's display driver, requesting 90 Hz (or switching back to 72 Hz) fails and puts the headset into a disconnect loop. The proxy adjusts the requested pixel clock by a few kHz so AMD's driver accepts the headset's native 90 Hz / 72 Hz timing cleanly.
- **Unlocks 90 Hz in SteamVR / SBoys3 (`CustomHeadsetOpenVR`):** On AMD GPUs, SteamVR never asks the headset to switch away from its default 72 Hz boot mode. When SteamVR opens the Dream Air SE, the proxy automatically switches it to 90 Hz (or 72 Hz) based on your Pimax setting.

*(Curious about the exact EDID data, driver disassembly, and upstream fixes for AMD/Pimax/Valve? See [TECHNICAL_REPORT.md](TECHNICAL_REPORT.md).)*

---

## Requirements

- **Headset:** Pimax Dream Air SE
- **GPU:** AMD Radeon GPU (Windows 10/11 64-bit)
- **Software:** Pimax Play (and optionally SteamVR / SBoys3 `CustomHeadsetOpenVR`)

---

## Installation

1. Download **`pimax-amd-90hz-fix-v0.1.zip`** from the [Releases](../../releases) page (or compile it yourself with `build.bat`).
2. Extract the ZIP to any folder.
3. Right-click **`install.bat`** and choose **Run as administrator**.

The installer automatically:
- Stops SteamVR and Pimax (`PiServiceLauncher` / `pi_server.exe`).
- Copies `amdlvr64.dll` into your Pimax Runtime folder and SteamVR `bin\win64` folder (auto-detected from the Windows Registry).
- Restarts Pimax (`PiServiceLauncher`).

No original files are overwritten or modified.

---

## How to Use

### Pimax Play
1. Open **Pimax Play** and switch the refresh rate to **90 Hz** (or back to **72 Hz**) as normal.

### SteamVR + SBoys3 (`CustomHeadsetOpenVR`)
1. Set your Dream Air SE to **90 Hz (Upscale)** in Pimax Play (so `"display_timing_selection": 1` is saved in `%LOCALAPPDATA%\Pimax\runtime\profile.json`).
2. In **SBoys3 / CustomHeadset**, set the Dream Air SE resolution to **2K (`1920x1920`)**.
3. Restart **SteamVR**. SteamVR Settings → General should now show **90 Hz**.

> **Optional manual override (SteamVR):** To force 90 Hz or 72 Hz in SteamVR without touching Pimax Play, create `%LOCALAPPDATA%\Pimax\runtime\amdlvr64_force_hz.txt` containing just `90` or `72`, then restart SteamVR.

---

## How to Verify It's Working

After starting Pimax Play or SteamVR, check the log file at:
```text
%LOCALAPPDATA%\Pimax\runtime\amdlvr64_90hz_fix.log
```
You should see a line ending in `=> rc=0` confirming the 90 Hz switch succeeded.

---

## Uninstall

Right-click **`uninstall.bat`** and choose **Run as administrator**.

This removes both copies of `amdlvr64.dll` and restarts Pimax, restoring everything 100% to stock.

---

## Building from Source

Requires Visual Studio (2019 / 2022 / 2026) or Visual Studio Build Tools with C++ x64 support:

```bat
build.bat
```

Builds a standalone 64-bit `amdlvr64.dll` (zero external dependencies beyond `KERNEL32.dll`) and prints its SHA-256 hash.

---

## License

MIT — see [LICENSE](LICENSE).
