# Pimax Dream Air SE — AMD 90 Hz Fix (`v0.1`)

A tiny, open-source, 100% reversible fix that unlocks **90 Hz mode on the Pimax Dream Air SE with AMD Radeon GPUs** (RX 9070 XT, RX 7900 XTX, and other AMD GPUs on Adrenalin).

### Supported Setups
- **Pimax Play** (native mode)
- **Pimax EVO** (native mode and **Pimax EVO OpenPort**)
- **SteamVR Direct Mode & SBoys3 (`CustomHeadsetOpenVR`)**

> [!TIP]
> **Support This Project**
> This fix is 100% free and open-source (MIT License). If it unlocked 90 Hz on your Dream Air SE with AMD and saved you hours of troubleshooting (or a GPU swap!), optional donations are greatly appreciated:
>
> [![Donate via PayPal](https://img.shields.io/badge/Donate-PayPal-00457C?style=for-the-badge&logo=paypal&logoColor=white)](https://paypal.me/Dvgportor)

---

## What It Does

This project provides a small `amdlvr64.dll` proxy placed next to Pimax (`pi_server.exe`) and SteamVR (`vrcompositor.exe`). It forwards everything to AMD's official LiquidVR driver in `Windows\System32` while fixing two AMD-specific issues:

- **Fixes the 90 Hz black screen in Pimax Play / Pimax EVO:** A tiny rounding mismatch between the Dream Air SE's EDID and AMD's display driver causes 90 Hz mode switches (and switching back to 72 Hz) to fail in an endless disconnect loop. The proxy adjusts the requested pixel clock by a few kHz so AMD's driver accepts the headset's native 90 Hz / 72 Hz mode cleanly.
- **Unlocks 90 Hz in Pimax EVO OpenPort + SteamVR / SBoys3 (`CustomHeadsetOpenVR`):** On AMD GPUs, SteamVR never asks the headset to switch away from its default 72 Hz boot mode. When SteamVR opens the Dream Air SE, the proxy automatically switches it to 90 Hz (or 72 Hz) based on your Pimax setting.

No original Pimax, SteamVR, Windows, AMD driver, or headset firmware files are modified or overwritten.

*(If you are from AMD, Pimax, or Valve engineering and would like the full technical root-cause report and telemetry, feel free to open an issue or reach out.)*

---

## Requirements

- **Headset:** Pimax Dream Air SE
- **GPU:** AMD Radeon GPU (Windows 10 / 11 64-bit)
- **Software:** Pimax Play / Pimax EVO (and optionally SteamVR / SBoys3 `CustomHeadsetOpenVR`)

---

## Installation

### Option 1 — One-Click Installer (Recommended)

1. Download **`PimaxAMD90HzFix-Setup-v0.1.exe`** from the [Releases](../../releases) page.
2. Double-click **`PimaxAMD90HzFix-Setup-v0.1.exe`** and accept the Administrator (UAC) prompt.
   - *(Note: Because this is an unsigned open-source community release, Windows SmartScreen may show a warning — click **More info → Run anyway**, or verify the SHA-256 hash / build from source below.)*
3. Click **Install / Update Fix**.

The installer automatically:
- Detects Pimax Play / Pimax EVO and SteamVR (including custom Steam library drives).
- Cleanly stops and restarts SteamVR and Pimax (`PiServiceLauncher` / `pi_server.exe`).
- Installs `amdlvr64.dll` without overwriting any stock files.
- Registers a standard uninstaller in **Windows Settings → Installed Apps**.

### Option 2 — Portable ZIP (Manual / Power Users)

1. Download and extract **`pimax-amd-90hz-fix-v0.1.zip`** from the [Releases](../../releases) page.
2. Right-click **`install.bat`** → **Run as administrator** (or manually copy `amdlvr64.dll` next to `pi_server.exe` and/or `vrcompositor.exe`).

---

## How to Use

### Pimax Play / Pimax EVO (Native Mode)
1. Open **Pimax Play / Pimax EVO** and select **90 Hz** (or switch back to **72 Hz**) normally.

### Pimax EVO OpenPort + SteamVR / SBoys3 (`CustomHeadsetOpenVR`)
1. Make sure the Dream Air SE is set to **90 Hz (Upscale)** in Pimax Play / Pimax EVO (saved as `"display_timing_selection": 1` in `%LOCALAPPDATA%\Pimax\runtime\profile.json`).
2. In **SBoys3 (`CustomHeadset`)**, set the Dream Air SE display resolution to **2K (`1920x1920`)**.
3. Start **Pimax EVO OpenPort** and launch (or restart) **SteamVR**.
4. Open **SteamVR Settings → General** — **Refresh Rate** should now show **90 Hz**.

> **Optional manual override (SteamVR):** To force 90 Hz or 72 Hz in SteamVR independently of Pimax's `profile.json`, create a text file at `%LOCALAPPDATA%\Pimax\runtime\amdlvr64_force_hz.txt` containing only `90` or `72`, then restart SteamVR.

---

## How to Verify It's Working

Click **View Log** in the installer, or open:
```text
%LOCALAPPDATA%\Pimax\runtime\amdlvr64_90hz_fix.log
```
A successful 90 Hz switch logs a line ending in `=> rc=0`, for example:
- Pimax Play / EVO: `SetDisplayMode 3840x1920 ... bumped pclk 769820 -> 769824 kHz ... => rc=0`
- SteamVR / SBoys3: `vrcompositor auto-switch Dream Air SE -> 3840x1920 @ 769824 kHz (90 Hz) => rc=0`

---

## Troubleshooting

- **SteamVR still shows 72 Hz:** Make sure SteamVR was completely closed and restarted after installing, that `amdlvr64.dll` is present in `SteamVR\bin\win64\`, and that `profile.json` has `"display_timing_selection": 1` (or use `amdlvr64_force_hz.txt` with `90`).
- **After a Pimax Play / EVO or SteamVR update:** If 90 Hz stops working after a software update, just run **`PimaxAMD90HzFix-Setup-v0.1.exe`** and click **Install / Update Fix** again.

---

## Uninstall (100% Reversible)

Use **any** of these methods:
- Uninstall **"Pimax Dream Air SE - AMD 90 Hz Fix"** from **Windows Settings → Installed Apps** (Control Panel → Programs and Features), **or**
- Run **`PimaxAMD90HzFix-Setup-v0.1.exe`** again and click **Uninstall Fix**, **or**
- Right-click **`uninstall.bat`** → **Run as administrator** (portable ZIP).

This removes both copies of `amdlvr64.dll` and restarts Pimax, restoring everything completely to stock.

---

## Building from Source

Requires Visual Studio (2019 / 2022 / 2026) or Visual Studio Build Tools with C++ x64 support:

```bat
build.bat
```

Compiles both standalone x64 `amdlvr64.dll` (only depends on `KERNEL32.dll`) and `PimaxAMD90HzFix-Setup-v0.1.exe` (with `amdlvr64.dll` embedded), and prints their SHA-256 checksums. Reproducible builds also run automatically via [GitHub Actions](.github/workflows/build.yml).

---

## Disclaimer & License

This is an **unofficial community project** and is not affiliated with, endorsed by, or supported by Pimax, AMD, or Valve. Use at your own discretion.

Licensed under the **MIT License** — see [LICENSE](LICENSE).
