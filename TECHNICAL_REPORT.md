# Technical Root Cause Report: Pimax Dream Air SE 90 Hz Failure on AMD GPUs

**Test Environment:**
- **Headset:** Pimax Dream Air SE (`Pimax K10`, `PVR1019`, EDID VID `0xD242` / PID `0x1019`, Lontium `LT7911UXE` FW `1.4.9`, MCU `0.0.37`, FPGA `0.1.1`)
- **GPU:** AMD Radeon RX 9070 XT (`PCI\VEN_1002&DEV_7550`)
- **Driver:** AMD Software: Adrenalin Edition `26.11.2` (`32.0.32029.2010`, `amdkmdag.sys`)
- **Software:** Pimax Play `2.0.4.164` (`pi_server.exe`), SteamVR `2.19.6` (`vrcompositor.exe`), SBoys3 `CustomHeadsetOpenVR 1.3.1`

---

## 1. Does This Affect All AMD GPUs (e.g. RX 7900 XTX)?

**Yes.** The root cause is in AMD's shared, architecture-independent WDDM/DAL display driver code (`amdkmdag.sys` → `Dal::DalWDDM`), not in RDNA 4 silicon. Any AMD GPU using the same Adrenalin DAL stack hits the exact same `SetDisplayMode` failure with the Dream Air SE's DisplayID 1.2 EDID.

---

## 2. Root Cause #1 — Integer-Truncation Mismatch Between Dream Air SE EDID and `amdkmdag.sys`

### 2.1 Dream Air SE EDID (Block 2, DisplayID 1.2 Type I Detailed Timings)

Dumping the headset's live 384-byte EDID via AMD LiquidVR (`EnumerateDisplays(flags=2)`), Block 2 (DisplayID 1.2 Type I timings, 10 kHz pixel-clock granularity) defines two modes:

| Mode | Active | H/V Totals | Exact PCLK Needed | Raw Type I Bytes | EDID Encoded PCLK | Actual Refresh | Integer Floor (`div`) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **72 Hz Native** (`preferred=1`) | `5088 x 2544` | `5648 x 2568 = 14,504,064` | `1,044,292.608 kHz` | `ec970188df132f02af805700ef0917000e800100` | **`1,044,290 kHz`** (`0x0197ec`) | **`71.999820 Hz`** | **`71`** (≠ 72) |
| **90 Hz Upscale** (`preferred=0`) | `3840 x 1920` | `4400 x 1944 = 8,553,600` | `769,824.000 kHz` | `b52c0108ff0e2f02af8057007f0717000e800100` | **`769,820 kHz`** (`0x012cb5`) | **`89.999532 Hz`** | **`89`** (≠ 90) |

Both pixel clocks are rounded **down** to the 10 kHz DisplayID grid, making both actual refresh rates slightly below their nominal integer Hz.

### 2.2 Kernel Driver Bug in `amdkmdag.sys` (`RVA 0x18bbd75..0x18bbda5`)

Full call chain from `pi_server.exe` to kernel space:

```text
pi_server.exe (RVA 0x18fc7d): ALVRDisplay::SetDisplayMode(3840x1920, pclk=769820 kHz)
  -> amdlvr64.dll (RVA 0x1b470): ALVRDirectToDisplayHiddenImpl::SetDisplayMode
  -> amdvlk64.dll (RVA 0x239980 -> 0x356b20): Pal::Wddm::PrivateScreen::SetDisplayMode
  -> D3DKMTEscape (0x03006c03)
  -> amdkmdag.sys (RVA 0x61e200 -> 0x5a29d0 -> 0x18bbc00): Dal::DalWDDM::setCustomDisplayMode
```

At `amdkmdag.sys` RVA `0x18bbd96..0x18bbda5` (Adrenalin `26.11.2`, driver `32.0.32029.2010`), AMD computes the requested refresh rate for `Dal2ModeQuery` using **truncating unsigned integer division**:

```asm
0x18bbd96: imul ecx, eax                  ; ecx = hTotal * vTotal = 8,553,600
0x18bbd99: imul eax, dword ptr [rdx], 1000 ; eax = 769,820 * 1000 = 769,820,000
0x18bbd9f: xor  edx, edx
0x18bbda5: div  ecx                       ; eax = 89 (TRUNCATED from 89.999532!)
```

DAL's EDID-parsed mode list stores the **rounded** refresh rates (**`72 Hz`** and **`90 Hz`**):
- `Dal2ModeQuery` searches for `3840 x 1920 @ 89 Hz`, finds no match, and fails (`false`).
- The failure propagates back up as `Pal -1` → `amdvlk64 -13` (`VK_ERROR_UNKNOWN`) → `amdlvr64` `2` (`ALVR_FAIL`).
- `pi_server.exe` logs `[err][PSRV] failed to SetDisplayMode with err=2` (global error sub code `35`) and resets the video link in an endless black-screen loop.

### 2.3 Why 72 Hz Works at Boot (and Proves the Same Bug Affects 72 Hz)

72 Hz (`5088 x 2544`) works at startup only because it is EDID Timing `[0]` (`preferred=1`). The DisplayPort link boots directly into Timing `[0]`, so `pi_server.exe` sees `GetDisplayMode()` already matches `5088 x 2544 @ 1,044,290 kHz` and **skips calling `SetDisplayMode()`**.

Explicitly calling `ALVRDisplay::SetDisplayMode` with 72 Hz's EDID pixel clock (`1,044,290 kHz`) **also fails with `err=2`** (`1,044,290,000 / 14,504,064 = 71 != 72`), while `1,044,293 kHz` (`72.000027 Hz` → floor `72`) succeeds with `err=0`.

### 2.4 Why CRU / Windows `EDID_OVERRIDE` Does Not Work

The Dream Air SE operates as an AMD hidden/private LiquidVR direct-mode display (`EnumerateDisplays(flags=2)`), not a Windows `DISPLAY` monitor under `HKLM\...\Enum\DISPLAY\`. AMD DAL reads the EDID directly over DP AUX/DDC (`dal_ddc_service_edid_query`).

---

## 3. Root Cause #2 — SteamVR `vrcompositor.exe` Never Calls `SetDisplayMode` on AMD LiquidVR

Disassembly of SteamVR `2.19.6` (`vrcompositor.exe`, RVA `0x156ca8..0x156cc8`):
- On **NVIDIA**, `vrcompositor.exe` enumerates direct modes and calls `NvAPI_D3D_DirectModeSetDisplayMode`.
- On **AMD LiquidVR**, `vrcompositor.exe` calls `ALVRDisplay::Open()` (`+0x48`) and immediately calls `ALVRDisplay::GetDisplayMode()` (`+0x58`), **never calling `ALVRDisplay::SetDisplayMode()` (`+0x60`)**.
- Consequently, SteamVR Direct Mode / SBoys3 (`CustomHeadsetOpenVR`) users on AMD remain locked to Timing `[0]` (`5088 x 2544 @ 72 Hz`) unless `SetDisplayMode` is invoked before `vrcompositor.exe` calls `GetDisplayMode()`.

---

## 4. Hardware Verification Results (RX 9070 XT + Dream Air SE)

### 4.1 Direct LiquidVR Harness

| Test Case | Pixel Clock Passed | `SetDisplayMode` | Presents | Measured Wall Cadence | Measured HW VSync (`GetPresentStats`) |
| --- | --- | --- | --- | --- | --- |
| Control (EDID raw 90 Hz) | `769,820 kHz` (`89.999532 Hz`) | **`2` (`ALVR_FAIL`)** | — | — | — |
| Fix A (exact 90.000000 Hz) | `769,824 kHz` (`90.000000 Hz`) | **`0` (`ALVR_OK`)** | 180 frames, 0 errors | **`89.9984 Hz`** (`11.1113 ms`) | **`89.9981 Hz`** (`11.1113 ms`) |
| Fix B (DisplayID +10 kHz) | `769,830 kHz` (`90.000701 Hz`) | **`0` (`ALVR_OK`)** | 110 frames, 0 errors | **`89.9960 Hz`** (`11.1116 ms`) | **`89.9949 Hz`** (`11.1117 ms`) |
| Restore 72 Hz Baseline | `1,044,293 kHz` (`72.000027 Hz`) | **`0` (`ALVR_OK`)** | 110 frames, 0 errors | **`72.0012 Hz`** (`13.8887 ms`) | **`72.0020 Hz`** (`13.8885 ms`) |

Both `769,824 kHz` and `769,830 kHz` lock at the identical ~`89.995–89.998 Hz` VSync cadence, confirming `amdkmdag.sys` (`0x18bbe05..0x18bbe54`) programs the DP link using the headset's own matched EDID mode once `Dal2ModeQuery` succeeds.

### 4.2 Full Live VR Session Verification (25+ Minutes, 43,000+ Frames)

With `pimax-amd-90hz-fix v0.1` installed on RX 9070 XT + Dream Air SE:
- **SteamVR (`vrcompositor.txt`):**
  ```text
  Using LiquidVR display mode 3840x1920 (769824000/8553600)
  Updated HMD Prop_DisplayFrequency_Float to 90.000000
  Game Info..............FPS Average Target 90  ApplicationTime CPU: 2.458ms / GPU: 5.519ms
  ```
- **Headset STM32 / Lontium LT7911UXE Firmware Log (`p3c_stm32_*.txt`):**
  ```text
  calc fps 0 => 90
  fps calc 90 cur 90 last 90, err(8000-8000-8000-8000) hitCnt stable/un 11/10
  [lt7911uxe_set_mipi_enabled] mipitx enabled: 1
  panel change to WORK_WELL
  state DISPLAY_STATE_VIDEO_STABLE_WAIT_PANEL_WORK_WELL => DISPLAY_STATE_WORK_ON
  Panel ON
  ```

---

## 5. Recommended Upstream Fixes

Any single fix below resolves Pimax Play on AMD; fixing SteamVR as well resolves SteamVR Direct Mode / SBoys3 natively:

1. **AMD Driver Team (`amdkmdag.sys`, `Dal::DalWDDM` RVA `0x18bbd99`):**
   Round to nearest integer instead of truncating (and use 64-bit arithmetic to avoid 32-bit overflow above 4.29 GHz):
   ```c
   uint64_t totalPixels = (uint64_t)hTotal * (uint64_t)vTotal;
   uint32_t refreshHz   = (uint32_t)(((uint64_t)pixelClockInKhz * 1000ULL + totalPixels / 2ULL) / totalPixels);
   ```

2. **Pimax Software Team (`pi_server.exe`, LiquidVR path around RVA `0x18fc26`) — fastest independent fix:**
   Before calling `ALVRDisplay::SetDisplayMode`, clamp `pixelClockInKhz` up so integer-floor refresh matches the rounded target Hz:
   ```c
   uint64_t totalPixels = (uint64_t)(hActive + hBlank) * (vActive + vBlank);
   uint64_t targetHz    = (pixelClockInKhz * 1000ULL + totalPixels / 2ULL) / totalPixels;
   uint64_t minPclkKhz  = (targetHz * totalPixels + 999ULL) / 1000ULL;
   if (pixelClockInKhz < minPclkKhz) {
       pixelClockInKhz = (uint32_t)minPclkKhz; // 769820 -> 769824 (90 Hz), 1044290 -> 1044293 (72 Hz)
   }
   ```

3. **Pimax Firmware Team (LT7911UXE EDID DisplayID 1.2 Block 2):**
   Round DisplayID Type I pixel clocks **up** instead of down (and update DisplayID + Block 2 checksums):
   - 90 Hz Timing `[1]`: `0x012cb5` (`769,820 kHz`) → **`0x012cb6`** (`769,830 kHz` = `90.0007 Hz`), or set `V_blank = 30` (`4400 x 1950 x 90 = 772,200 kHz`, exact `90.000000 Hz` on the 10 kHz grid).
   - 72 Hz Timing `[0]`: `0x0197ec` (`1,044,290 kHz`) → **`0x0197ed`** (`1,044,300 kHz` = `72.0005 Hz`).

4. **Valve / SteamVR Team (`vrcompositor.exe`):**
   Add `ALVRDisplay::SetDisplayMode()` support to the AMD LiquidVR direct-mode path (parity with `NvAPI_D3D_DirectModeSetDisplayMode`) so multi-mode HMDs can switch resolution and refresh rate natively in SteamVR on AMD GPUs.
