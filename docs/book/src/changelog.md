# Changelog

## Unreleased (Windows 11 port, performance and concurrency)

### Windows 11 port

- Native WGC capture for windows and monitors, with DXGI Desktop Duplication as
  the monitor fallback; D3D11 GPU scaler/CAS and NV12/P010 output.
- NVENC/AMF/QSV/MediaFoundation hardware encoding with libx264/CPU fallback and
  vendor low-latency option tables. Full-range color support.
- WASAPI system loopback, microphone and per-process audio; recording-only
  gain, limiter and VU; COM lifetime guards for async process loopback.
- Win32 layered overlay, native tray icon, `RegisterHotKey` hotkeys, toast
  notifications and Win32 region selector (`sgsr-ui.exe`).
- Instant Replay screen/window picker (`CaptureSourcePicker`) with
  `ask_capture_source_on_start`; shows on explicit activation only and can be
  disabled. Continuous ring buffer; saving does not restart it by default.
- Windows capture targets `-w monitor:<device>`, `-w window:<hwnd>` and
  `-w portal` (native picker fallback).
- Windows capture now applies `-s`/output resolution through the D3D11 scaler
  (previously it always recorded the native monitor/window size), including
  region crops and 720p-style presets.
- UTF-8 paths, hidden/UNC/Unicode/long-path support (`WinPath`), atomic config
  saves and screenshot-specific scaler/resolution settings.
- Windows overlay **Auto** framerate now resolves to **CFR** (selected FPS;
  verified 60/1 at 16.67 ms PTS) for smooth playback. **Variable** remains an
  explicit option; Linux Auto stays VFR.
- `packaging/windows/build_dist.ps1` stages `sgsr.exe`, `sgsr-cli.exe`,
  `sgsr-ui.exe`, the DLL/static library, FFmpeg DLLs and helper tools.

### Performance

- Bounded packet writer queue moves mux/disk writes off the capture thread and
  drops the oldest packet instead of stalling.
- WGC fingerprint/readback now runs only in `-fm content`; normal CFR/VFR
  records every delivered frame and avoids per-frame GPU readback stalls.
- Frame pacing deadline math with a capped catch-up (max 2 duplicate frames)
  and stale-frame skipping.
- MMCSS capture/audio thread priorities; once-per-second `-verbose` metrics for
  capture/scaler/encode/mux, queue depth and drops.
- `tools/benchmark-win.ps1` recording benchmark.

### Concurrency and SDK

- C ABI v3 with `sgsr_start_ex` size validation, replay recording controls and
  `sgsr_query_info`.
- One engine per process, handle registry with refcounts, idempotent `stop()`,
  callback reentrancy rejection and no events after stop.
- Serialized screenshots with a 5 s deadline; FIFO replay-save queue.
- AF_UNIX IPC hardening (socket width, timeouts, fragmented requests,
  correlated deferred replies, shutdown wakeups); overlay RPC timeouts.
- Rust SDK `Send + Sync` controls, UTF-8 validation; Tauri lifecycle
  serialization and no state lock while joining the engine.

### Tests and docs

- New core tests: C ABI v3/layout/concurrency, replay-disk race, IPC stress,
  platform init races, packet queue, frame pacing, perf metrics, Windows
  capture/output-resolution/encoder/WASAPI/paths/recorder args/picker/config.
- Expected suites: 18 core, 5 overlay, 13 Rust mock, 20 Rust FFI, 4 Tauri, plus
  CLI smoke.
- Added `docs/WINDOWS_PORT.md` architecture/settings/limitations and
  `docs/CONCURRENCY_TESTING.md` (PageHeap, Application Verifier, ASan/TSan).

## Unreleased (overlay per-track-only + slider + tray)

- Overlay Audio is per-input-only: global Mic/App/Screen controls removed from
  the UI and no longer emitted (engine keeps them as deprecated fallbacks).
- New real `Slider` widget (drag, arrows, wheel, double-click reset) on every
  audio input row; combo text truncated so the remove button always fits.
- System tray integrated in `sgsr-ui` only (`org.kde.StatusNotifierItem`,
  toggle on click, `show_tray_icon` setting); no right-click menu in v1
  (libdbus aborts on nested dbusmenu layouts); SDK stays headless.
- Tests: `test-volparse` meson suite, `tools/test_volumes_e2e.sh` (proves -6dB
  per halving on real recordings), `tools/test_tray_sni.sh` (bus checks).
- Docs: per-track-only usage, tray section, `sgsr-ui.1` additions.

## 0.3.0-souris (historical, C ABI v2)

- `libsouris_gsr.a/so` + `meson test gain` + `tools/archive_libsouris.sh` + CI ffi link.
- Gain formats `u8/s64/dbl(+p)`, word-start mic heuristic, VU peak + `LEVEL_METER`.
- App sink honors single custom `vol=`, warns on mixed.
- IPC `set-volumes` + `sgsr-cli set-volumes`.
- C ABI v2 (superseded by v3): `REGION x/y`, `FOCUSED`, portal token/restore,
  real monitor enumerate.
- SDK `Engine::start_engine`, streaming URLs, portal token, `embed_stream/volumes/list`.
- Overlay per-input `vol` rows, no silent app-audio drop.
- Docs: man examples, `docs/book` mdBook, fixed volume FAQ.
- Fix: `sgsr_screenshot` NULL `running` segfault.
