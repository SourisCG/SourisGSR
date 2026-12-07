# SourisGSR — multiplatform fork of GPU Screen Recorder

Fork of [GPU Screen Recorder](https://git.dec05eba.com/gpu-screen-recorder/about/)
(`dec05eba`, GPL-3.0-only) + [ShadowPlay-style overlay UI](https://git.dec05eba.com/gpu-screen-recorder-ui/about/)
for **Linux + Windows** with maximum reuse of the existing C core and an embeddable Rust SDK.

> **Officially supported: Wayland + Windows 11.**
> X11 and Windows 10 are *best-effort*: if something breaks there, it may take
> a long time to fix or be closed as `WONTFIX` outright. See `SUPPORT.md`.

## Monorepo layout

```
core/                 gpu-screen-recorder upstream (CLI + AV pipeline) + SourisGSR changes
  include/souris_gain.h / src/souris_gain.c        0-100% recording-only gain + VU peak
  include/capture/win_capture.h                    WGC (default) + DXGI (fallback)
  include/souris_win_audio.h                       WASAPI loopback/mic/per-app
  include/encoder/video/souris_win_encode.h        NVENC/AMF/QSV/MF mapping
  src/souris_gsr.c                                 embeddable C ABI v3 (handle registry)
  src/cli/ipc.c + tools/gsr-cli/                   set-volumes live + get-level ready
  tests/test_gain.c                                meson test (offline)
docs/WINDOWS_PORT.md                               Windows architecture and port notes
overlay/              ShadowPlay overlay (same options Linux/Win)
  src/gui/SettingsPage.cpp                         globals + per-input vol= rows
  src/Overlay.cpp                                  no silent app-audio drop
docs/book/            English mdBook (build-linux/windows, usage, arch, sdk)
include/souris_gsr.h  stable C ABI v3 (sole surface for the SDK)
sdk/rust/             souris-gsr-sdk (mock + Engine ffi), Tauri plugin, examples
tools/archive_libsouris.sh  libsouris_gsr.a helper for Unix SDK link
tools/benchmark-win.ps1     Windows recording benchmark (ffprobe stats)
tools/test-cfr-pipeline.ps1 Windows 60/1 CFR end-to-end check under CPU load
```

Docs: `docs/book/src/` (`mdbook build docs/book`). Windows port details:
[`docs/WINDOWS_PORT.md`](docs/WINDOWS_PORT.md), concurrency tests:
[`docs/CONCURRENCY_TESTING.md`](docs/CONCURRENCY_TESTING.md), benchmark:
[`tools/benchmark-win.ps1`](tools/benchmark-win.ps1).
Man: `core/gpu-screen-recorder.1`, `core/gsr-cli.1`.

## What's new in SourisGSR

### 1. OBS-style 0-100 volume modifier — recording only
Never touches the system volume. Software gain applied post-capture.
- CLI: `-mic-volume 0-100 -system-volume 0-100 -app-volume 0-100`
  (defaults 100) + per-input `-a "default_output|vol=80|default_input|vol=90"`.
  ```sh
  gpu-screen-recorder -w portal -f 60 -a default_output -a default_input \
    -mic-volume 90 -system-volume 80 -o video.mp4
  gsr-cli -ipc "$XDG_RUNTIME_DIR/gsr.sock" set-volumes 80 100 90
  ```
- Overlay UI: globals + per-row `vol` entries emitting `|vol=`, no silent drops.
- SDK: `.mic_volume(90).system_volume(80)` + hot `set_volumes()` + `LevelMeter` VU.

### 2. Individual windows
- Linux: already exists (`-w window|focused|portal`). On Wayland the picker is
  the portal (`GNOME >=43 / KDE >=5.27 / Hyprland` do list windows;
  `xdg-desktop-portal-wlr` is monitors-only — a backend limitation, not ours).
- Windows 11: native `WGC` for windows and monitors (`-w window:<hwnd>`,
  `-w monitor:<device>`), with `DXGI` Desktop Duplication as the monitor
  fallback. `-w portal` maps to the native WGC picker on Windows.
- The overlay also has a Win32 capture-source picker (monitors and real
  top-level windows) and a Win32 region selector.

### 3. Embeddable Rust SDK (full control)
```rust
use souris_gsr_sdk::{Recorder, Source, Codec};
let rec = Recorder::builder()
    .source(Source::portal())
    .fps(60).codec(Codec::Auto)
    .mic_volume(80).system_volume(100)
    .on_event(|e| println!("{e:?}"))
    .start()?;
rec.stop()?;
// Real engine (ffi): .start_engine()? + .output_url(rtmp://) + .replay() + list_*()
```
See `sdk/rust/` + `docs/book/src/sdk-rust.md`. C ABI v3: `include/souris_gsr.h`
(`sgsr_start_ex/stop/pause/resume/save_replay/screenshot/set_volumes`, replay
recording controls, `sgsr_query_info`, enumeration, `LEVEL_METER`). One engine
per process; lifecycle calls are rejected from event callbacks.

### 4. Native Windows 11 backend
- **Capture**: Windows.Graphics.Capture (WGC) for windows and monitors, DXGI
  Desktop Duplication as the monitor fallback. D3D11 GPU scaling + CAS with a
  same-device zero-copy handoff where capture and encoder share the device;
  cross-device or software paths use shared handles or CPU staging.
- **Encode**: NVENC, AMF, QSV and MediaFoundation, with libx264/CPU fallback.
  Vendor low-latency option tables (`win_encoder_settings.c`) and 8/10-bit
  NV12/P010 output.
- **Framerate**: in the Windows overlay, **Auto maps to Constant (CFR)** at the
  selected FPS (60/1, 16.67 ms PTS) for smooth playback. Choose **Variable**
  explicitly only when smaller VFR files matter; Linux keeps Auto → VFR. CLI
  users pass `-fm cfr` or `-fm vfr` explicitly.
- **Audio**: WASAPI system loopback, microphone and per-process loopback;
  recording-only gain/limiter/VU.
- **Overlay**: Win32 layered overlay, native tray icon, `RegisterHotKey`
  hotkeys and notifications. Instant Replay uses a continuous ring buffer;
  saving a clip does not restart it. On explicit activation the overlay can
  show a screen/window picker (`ask_capture_source_on_start`, enabled by
  default on Windows).
- **Performance**: bounded capture→encoder frame queue (depth 8) and a
  dedicated encoder thread on Windows, so capture never blocks on encode,
  replay append or disk I/O. CFR keeps a contiguous timeline: every missed
  PTS slot is encoded as a duplicate instead of being skipped (verified 60/1
  with 16.67 ms deltas under CPU load). Adds a 6-buffer WGC pool, a bounded
  packet writer queue, MMCSS thread priorities and once-per-second `-verbose`
  metrics (capture, scaler, encode, mux, duplicate, queue/drop counters).
- **Concurrency**: handle registry with refcounts, idempotent `stop()`,
  serialized screenshots with a 5 s deadline, FIFO replay-save queue, AF_UNIX
  IPC with timeouts and WASAPI COM lifetime guards.

## Build

Linux (core CLI):
```sh
# deps: wayland x11 ffmpeg libva libdrm libpulse libcap vulkan-headers
#       libdbus libpipewire (portal) meson ninja gcc pkg-config
meson setup build && ninja -C build
```

Overlay UI (Linux):
```sh
# upstream submodule (same as upstream, not vendored here):
git clone https://repo.dec05eba.com/mglpp overlay/depends/mglpp
meson setup overlay-build overlay && meson compile -C overlay-build
```

Windows 11 (`Meson + MSVC`, FFmpeg/vcpkg deps):
```powershell
# Prereqs: VS 2022 (MSVC v143 + Windows SDK), Python 3.10+, Ninja,
# pkg-config, Rust, and FFmpeg shared dev build (or vcpkg).
python -m pip install meson ninja
$env:PKG_CONFIG_PATH = "C:\ffmpeg\lib\pkgconfig;$env:PKG_CONFIG_PATH"
$env:INCLUDE = "C:\ffmpeg\include;C:\vcpkg_installed\x64-windows\include;$env:INCLUDE"
$env:LIB = "C:\ffmpeg\lib;C:\vcpkg_installed\x64-windows\lib;$env:LIB"
powershell -ExecutionPolicy Bypass -File packaging\windows\build_dist.ps1
```
`build_dist.ps1` builds `sgsr.exe`, `sgsr-cli.exe`, `libsouris_gsr`/DLL,
`sgsr-ui.exe` and helper tools, runs the core tests (19) and overlay tests
(5), then stages `dist\windows`. `tools/test-cfr-pipeline.ps1` records a
1080p60 CFR clip with background CPU load and asserts 60/1 with all PTS
deltas at 16.67 ms. The Windows overlay uses the vendored `overlay/win32_mglpp`
backend, so no `mglpp`/`mgl` clone is required (that is Linux-only). It also
builds the SDK with `--features ffi`. See
[`docs/book/src/build-windows.md`](docs/book/src/build-windows.md).

Rust SDK (mock offline, engine with link):
```sh
cargo test --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml   # 13 mock tests
./tools/archive_libsouris.sh /tmp/sgsr-build /tmp/sgsr-native
SOURIS_GSR_LIB_DIR=/tmp/sgsr-native cargo test --features ffi \
  --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml             # 20 FFI tests
cargo test --manifest-path sdk/rust/tauri-plugin-souris-gsr/Cargo.toml  # 4 Tauri tests
```
On Windows set `SOURIS_GSR_LIB_DIR` to the Meson core build directory
(`souris_gsr.lib` is generated/copied from `libsouris_gsr.a`).

## Syncing with upstream (no `clone` inside this folder)
This folder already has `origin`; upstream comes via remotes + `read-tree`:
```sh
git remote -v  # origin + upstream-core/upstream-ui
git fetch --all
# re-import example (already done):
git merge -s ours --no-commit --allow-unrelated-histories upstream-core/master
git read-tree --prefix=core/ -u upstream-core/master
git commit
```

## License
GPL-3.0-only (inherited from upstream). Everything new (gain, Windows
capture/audio/overlay backends, C ABI, SDK) is also GPL-3.0-only. Apps linking
the SDK must be GPL-3.0.
