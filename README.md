# BeitongSenseBridge

Ultra-lightweight native Windows C++20 application that bridges a **Beitong Kunpeng 70** (including KP70A / A1 / B / C 6D / 异环 variants) into a native wired **PS5 DualSense** (`VID_054C&PID_0CE6`) with **adaptive triggers**, **grip rumble**, and **KP70C shoulder haptics**.

> **Hardware verification**: Tested on **Beitong Kunpeng 70A (KP70A)**.

Designed to use minimal disk, RAM, and CPU:
- **Single standalone `.exe` (~240 KB)** — zero `.NET`, zero `libVIIPER.dll` / Go runtime, zero `onnxruntime`, zero external DLLs.
- **Native C++ USB/IP DualSense server** talking directly to `usbip-win2` (`usbip2_ude`).
- **Low resource footprint** — event-driven native Win32 system tray UI, zero heap churn in the 250 Hz controller loop, automatic working-set trim.

## Features
- **Full DualSense Adaptive Trigger Emulation** mapped to Kunpeng 70 force triggers (`0x56` Race / Shot / Gun modes):
  - Native DualSense effects: Feedback (`0x21`), Bow (`0x22`), Galloping (`0x23`), Weapon (`0x25`), Vibration (`0x26`), Machine (`0x27`), and legacy modes (`0x01`, `0x02`, `0x05`, `0x06`, `0x11`, `0x12`).
  - Dynamic trigger-position emulation for two-stage **Bow** draw/rupture/rearm, graded multi-zone resistance/vibration, and **Galloping / Machine** rhythms.
  - Synthesizes DualSense trigger-status feedback bytes in USB input reports so strict native Sony PC ports work accurately.
- **Grip Rumble + KP70C Shoulder Haptics**:
  - Forwards both DualSense HID rumble and 4-channel 48 kHz USB audio haptics to Kunpeng 70 grip motors (and KP70C 6D shoulder motors).
  - Built-in **Windows default playback device protection** prevents Windows from switching your speakers/headphones to the virtual DualSense audio device.
- **Auto-Detect & Safe Isolation**:
  - Automatically detects Kunpeng 70 arrival/removal via `WM_DEVICECHANGE`.
  - Uses **HidHide** to cloak the physical XInput pad from games (preventing double inputs) and cycles only the Kunpeng USB port so existing handles detach cleanly.
  - Always restores HidHide and detaches the virtual DualSense on disconnect, pause, exit, Ctrl+C, or Windows shutdown.
- **System Tray + Optional CLI**:
  - Runs quietly in the Windows system tray with live toggles for Auto-Bridge, Adaptive Triggers, Grip Rumble, Shoulder Haptics, USB Audio Haptics, strength presets, and Start with Windows.
  - Supports `--cli`, `--devices`, and command-line flags for headless usage.

## Prerequisites
1. Put your **Beitong Kunpeng 70** in **XInput mode** and close Beitong Zhikong / Gamepad Assistant if it holds the HID control interface.
2. Install the two required open-source Windows drivers (if not already installed):
   - **[HidHide](https://github.com/nefarius/HidHide/releases)** — hides the physical XInput device from games while allowing `BeitongSenseBridge.exe` to read it.
   - **[usbip-win2](https://github.com/vadimgrn/usbip-win2/releases)** (`usbip2_ude` UDE driver) — attaches the local virtual DualSense USB device.

## Usage
- **Tray mode (default)**: double-click `BeitongSenseBridge.exe`. Right-click (or left-click) the tray icon to toggle features, adjust grip/shoulder strength, or enable Start with Windows.
- **CLI / headless mode**:
  ```powershell
  .\BeitongSenseBridge.exe --cli
  ```
- **Check drivers & connected Kunpeng 70**:
  ```powershell
  .\BeitongSenseBridge.exe --devices
  ```
- **All CLI flags**:
  ```text
  --cli                    Run in console mode (Ctrl+C to stop)
  --devices                List detected Kunpeng 70 devices and driver status
  --no-triggers            Disable adaptive triggers
  --no-grips               Disable grip rumble
  --no-shoulders           Disable KP70C shoulder haptics
  --no-audio-haptics       HID-only DualSense (skip 4-ch USB audio endpoint)
  --grip-gain <0..200>     Grip rumble strength percent (default 80)
  --shoulder-gain <0..100> Shoulder haptics percent (default 65)
  -h, --help               Show help
  ```

> **Note on UAC**: When bridging starts, Windows requires a one-time Administrator approval to cycle the Kunpeng USB port so games drop existing XInput handles (`IOCTL_USB_HUB_CYCLE_PORT`). If you run `BeitongSenseBridge.exe` elevated (or via an elevated Scheduled Task at logon), no UAC prompt is needed.

## Building from Source

### With Zig (recommended — zero IDE required)
```powershell
.\build.ps1 -RunTests
```
Pass `-Zig path\to\zig.exe` if Zig is not in `PATH`. Output: `build\BeitongSenseBridge.exe`.

### With CMake (MSVC / Clang / MinGW)
```powershell
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build --output-on-failure
```

## Credits & References
- [KunpengHaptics](https://github.com/gray-raven-star/KunpengHaptics) — Beitong Kunpeng 70 HID control protocol, PID list, HidHide isolation, and haptic curve tuning.
- [ApexSenseBridge](https://github.com/ReynArts/ApexSenseBridge) & [VIIPER](https://github.com/Alia5/VIIPER) — DualSense composite USB descriptor, adaptive trigger translation, and audio endpoint protection.
