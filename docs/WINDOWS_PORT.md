# SourisGSR — Windows 11 Architecture & Porting Guide

This document describes the complete Windows 11 multiplatform implementation of **SourisGSR** (fork of `gpu-screen-recorder`), maintaining exact feature and flag parity with Linux.

---

## 1. Architectural Overview

SourisGSR on Windows 11 is built around native high-performance Windows APIs to achieve zero-copy, low-latency screen recording, instant replay, and streaming:

```text
┌────────────────────────────────────────────────────────────────────────┐
│                        SourisGSR Windows 11                           │
├──────────────────────────────────┬─────────────────────────────────────┤
│        User Interfaces           │          Programmatic APIs          │
│  • sgsr-cli.exe (CLI recorder)   │  • stable C ABI v3 (souris_gsr.h)   │
│  • sgsr-ui.exe (ShadowPlay HUD)  │  • souris-gsr-sdk (Rust crate)      │
├──────────────────────────────────┴─────────────────────────────────────┤
│                           Core Subsystems                              │
├─────────────────────┬───────────────────┬──────────────────────────────┤
│    Video Capture    │   Video Encode    │        Audio Engine          │
│  • WGC (WinRT)      │  • NVENC (D3D11)  │  • WASAPI Loopback (System)  │
│    Windows & Screens│    H264/HEVC/HDR  │  • WASAPI Microphone         │
│  • DXGI OutputDup   │  • Fallbacks:     │  • WASAPI Per-App Audio      │
│    Direct Monitor   │    AMF, QSV, MF,  │  • SourisGain DSP Limiter    │
│    Fallback         │    libx264        │    & Noise Suppression       │
├─────────────────────┴───────────────────┴──────────────────────────────┤
│                        Platform Abstraction                            │
│  • Win32 layered click-through transparent window HUD                  │
│  • RegisterHotKey global hotkeys (Alt+F9, Alt+F10, Alt+F12)            │
│  • Shell_NotifyIcon system tray icon                                   │
│  • Monotonic QPC clock, Win32 threads, mutexes, and AF_UNIX IPC        │
└────────────────────────────────────────────────────────────────────────┘
```

---

## 2. Capture Engine (`core/src/capture/win/`)

1. **Windows.Graphics.Capture (WGC)**:
   - Primary capture engine for both **individual windows** (`HWND`) and **monitors**.
   - Implemented in `core/src/capture/win/wgc.cpp` using C++/WinRT.
   - Captures D3D11 frames via `Direct3D11CaptureFramePool` with hardware acceleration.
   - Preserves window content even when occluded or moved.

2. **DXGI Desktop Duplication (Fallback)**:
   - Implemented in `core/src/capture/win/dxgi.cpp`.
   - Used for direct monitor capture when WGC is not present or hardware cursor diagnostics are needed.
   - Properly enumerates GPU adapters via `IDXGIFactory1::EnumAdapters1` to bind devices to the correct physical monitor output.

---

## 3. Video Encoding (`core/src/encoder/video/souris_win_encode.c`)

Hardware video encoding uses D3D11 texture sharing with the following selection hierarchy:
1. **NVENC (NVIDIA)**: Primary stable hardware encoder for H.264, HEVC, and 10-bit HDR on RTX/GTX GPUs.
2. **AMF (AMD)**: High-performance fallback on Radeon hardware (experimental).
3. **QSV (Intel)**: Hardware fallback on Intel Arc / Iris Xe (experimental).
4. **MediaFoundation (MF)**: Native Windows fallback (experimental).
5. **libx264**: CPU software encoder fallback when hardware is unsupported (experimental).

---

## 4. Audio Engine (`core/src/souris_win_audio_wasapi.cpp`)

- **System Audio**: `IAudioClient` in loopback mode captures full-fidelity system playback at native sample rate (48000 Hz, stereo).
- **Microphone**: Direct capture from default communication or user-selected recording endpoints.
- **Process Audio (`TargetProcessId`-only)**: Per-app loopback via Windows 10/11 `ActivateAudioInterfaceAsync` (`AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK`) targeting only the selected `TargetProcessId` — never injects into or hooks the game process.
- **DSP & Volumes**: 0–200% recording-only volume scaling via `souris_gain.c`, OBS-style brickwall soft-knee limiter at -1 dBFS, and real-time dBFS post-fader VU metering. Never modifies the Windows OS mixer.

---

## 5. Overlay & ShadowPlay HUD (`overlay/`)

- Runs standalone as `sgsr-ui.exe` (with `Shell_NotifyIconW` system tray icon in `TrayIconWin.cpp`).
- **Anti-Cheat Hygiene (Zero Injection / Zero Hooks)**:
  - **Zero DLL injection**, **zero `Present`/D3D11 hooks**, **zero `WH_KEYBOARD_LL`/`WH_MOUSE_LL` hooks**, **zero kernel drivers**, and **zero `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`**.
  - **Main Overlay Lifecycle (`SW_HIDE`)**: Implemented in `OverlayWin.cpp`. Whenever the ShadowPlay overlay is closed (`Esc`, Close card, or `Alt+Z`), the window is immediately hidden via `ShowWindow(hwnd, SW_HIDE)` — it NEVER leaves a persistent fullscreen `WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT` window active over games.
  - **Compact Toast Popups (`NotificationPopupWin.cpp`)**: Uses small, tightly bounded `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT` toast windows rendered via GDI+ layered bitmaps (`UpdateLayeredWindow`) that auto-hide on timeout without stealing focus.
  - **Global Hotkeys (`GlobalHotkeysWin.cpp`)**: Uses Win32 `RegisterHotKey` exclusively on a dedicated message-only window (`HWND_MESSAGE`):
    - `Alt + Z`: Toggle ShadowPlay overlay (`SW_SHOW` / `SW_HIDE`).
    - `Alt + F9`: Toggle manual recording (start / stop).
    - `Alt + F10`: Save instantaneous replay buffer (default: last 5 minutes).
    - `Alt + Shift + F10`: Toggle Instant Replay.
    - `Alt + F12`: Take screenshot.
- **System Tray**: Native Windows tray icon (`Shell_NotifyIconW`) with right-click menu and command queue.

---

## 5.1 Distribution & Code Signing

- For public Windows 11 distribution, sign `sgsr.exe`, `sgsr-cli.exe`, `sgsr-ui.exe`, and `souris_gsr.dll` with an **Authenticode EV or OV code-signing certificate** (SHA-256 + RFC 3161 timestamp) to establish publisher reputation with Windows SmartScreen and anti-cheat telemetry.

---

## 6. Rust SDK & C ABI v3 (`sdk/rust/souris-gsr-sdk/`, `include/souris_gsr.h`)

- **C ABI Version 3**:
  - `sgsr_version()` and `sgsr_api_version()`.
  - `sgsr_start_replay_recording()`, `sgsr_stop_replay_recording()`, `sgsr_toggle_replay_recording()`.
  - `sgsr_query_info()`: Structured system, GPU, and display-server data.
  - Safe post-fader stereo audio levels protected against `NaN` / `inf`.
- **Rust SDK**:
  - Idiomatic builder: `.bitrate_mode()`, `.framerate_mode()`, `.tune()`, `.pixel_format()`.
  - Path tracking in `Event::Started { path }` and `Event::Stopped { path }`.
  - Elimination of duplicate events (pure event trampoline from C ABI worker thread).
  - Cross-platform unit tests using `std::env::temp_dir()`.

---

## 7. Building & Testing on Windows 11

### Requirements:
- Windows 11 (build 22000+)
- LLVM / `clang-cl` (LLVM 18+) or MSVC v143+
- Rust toolchain (`cargo` 1.80+)
- Python 3.10+
- Ninja 1.11+

### Build Commands:
```powershell
# Build Windows CLI and verification suite
powershell -ExecutionPolicy Bypass -File packaging/windows/build_dist.ps1

# Run Rust SDK unit & integration tests
cargo test --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml

# Run C ABI v3 verification test
.\test_c_abi_v3.exe
```

### Folder Navigation Troubleshooting

- **Hidden/system folders** (`AppData`, `ProgramData`, `$Recycle.Bin`) are
  intentionally listed by the folder chooser. They are valid destinations;
  hidden attributes are no longer used to filter directories.
- **Permission denied** folders show an inline error and keep the previously
  opened directory instead of leaving the pane blank. Point the chooser at a
  folder the user can read, or grant access through Explorer's security tab.
- **UNC paths** (`\\server\share`) are supported. The chooser stops at the
  share root and then offers *This PC* (the drive list) when navigating up.
- **Unicode and spaces** in folder names are preserved end-to-end; paths are
  converted to UTF-16 only at the Win32 call boundary.
- **Long paths** (>= `MAX_PATH`) are accepted by the path helpers. The core
  platform layer uses the `\\?\` prefix when creating directories so recorder
  output directories can exceed 260 characters where the OS allows it.
- **"This PC" is not a filesystem path**: pressing *Save* while the drive list
  is visible keeps the previously selected directory rather than writing a
  stale path into the settings field.
