# SourisGSR — Windows 11 Architecture & Porting Guide

This document describes the native Windows 11 implementation of **SourisGSR**
(fork of `gpu-screen-recorder`). It keeps flag and feature parity with Linux
while using Windows capture, encode, audio, overlay and IPC primitives.

---

## 1. Architectural overview

```text
┌────────────────────────────────────────────────────────────────────────┐
│                        SourisGSR Windows 11                           │
├──────────────────────────────────┬─────────────────────────────────────┤
│        User interfaces           │          Programmatic APIs          │
│  • sgsr.exe / sgsr-cli.exe       │  • stable C ABI v3 (souris_gsr.h)   │
│  • sgsr-ui.exe (ShadowPlay HUD)  │  • souris-gsr-sdk (Rust crate)      │
├──────────────────────────────────┴─────────────────────────────────────┤
│                           Core subsystems                              │
├─────────────────────┬───────────────────┬──────────────────────────────┤
│    Video capture    │   Video encode    │        Audio engine          │
│  • WGC (WinRT)      │  • NVENC (D3D11)  │  • WASAPI loopback (system)  │
│    windows/screens  │    H264/HEVC/AV1  │  • WASAPI microphone         │
│  • DXGI OutputDup   │  • AMF, QSV, MF   │  • WASAPI per-app loopback   │
│    monitor fallback │  • libx264 / CPU  │  • gain, limiter, VU meter   │
├─────────────────────┴───────────────────┴──────────────────────────────┤
│                        Platform abstraction                            │
│  • Win32 layered click-through HUD + Win32 region selector             │
│  • RegisterHotKey global hotkeys, Shell_NotifyIcon tray                │
│  • QPC monotonic clock, Win32 threads/mutexes, AF_UNIX IPC             │
│  • MMCSS priorities, bounded capture→encoder + writer queues           │
└────────────────────────────────────────────────────────────────────────┘
```

---

## 2. Capture engine (`core/src/capture/win/`)

### 2.1 Windows.Graphics.Capture (WGC)

- Primary backend for **individual windows** (`HWND`) and **monitors**.
- Implemented in `wgc.cpp` with C++/WinRT and
  `Direct3D11CaptureFramePool`; frames arrive as D3D11 BGRA textures.
- Window content is preserved when occluded, moved or partially off-screen.
- `souris_wgc_session_create_from_picker_ex()` shows the native Windows
  Screen/Window picker on an STA thread with a visible, foreground owner
  window. It reports OK, canceled, timeout (120 s) or failure separately, so a
  user cancel is not misreported as a capture error.
- `-w portal` is accepted on Windows as a CLI fallback that opens this picker.

### 2.2 DXGI Desktop Duplication (fallback)

- Implemented in `dxgi.cpp`; monitors only.
- Enumerates adapters/outputs with `IDXGIFactory1` and creates the D3D11
  device on the adapter that owns the requested output.
- Recreates duplication after `DXGI_ERROR_ACCESS_LOST`.
- Composites the hardware cursor in a shader; monochrome/masked cursor shapes
  are not composed yet (see known limitations).

### 2.3 Scaling, color and zero-copy handoff

- `d3d11_scaler.cpp` provides a D3D11 GPU scaler (Lanczos-3, bicubic, area,
  bilinear or auto) plus CAS sharpening, BGRA → NV12/P010 conversion via
  `ID3D11VideoProcessor`, and limited/full color-range selection.
- Capture passes its own `ID3D11Device`/context to
  `gsr_video_encoder_d3d11_set_capture_device()`. When the encoder can use the
  same device, the captured texture is submitted directly (same-device
  zero-copy) into `AV_PIX_FMT_D3D11`.
- If capture and encoder devices differ, the encoder tries an `IDXGIResource`
  shared handle; if that is unavailable it falls back to a staging texture and
  CPU upload. Zero-copy is therefore the fast path, not a guarantee.
- Region capture uses `CopySubresourceRegion` into a cropped texture before
  scaling.

### 2.4 Damage tracking

- WGC has no dirty-rect API and delivers frames even for static content.
- **Content mode only:** with `-fm content`, `gsr_capture_win_is_damaged()`
  fingerprints frames with a cheap 64×40 downscale hash and skips re-encoding
  unchanged content.
- **Normal CFR/VFR:** a newly delivered WGC frame is damaged by definition, so
  no fingerprint/readback runs. Every delivered frame is recorded. This avoids
  a per-frame GPU readback stall in the common recording path.
- DXGI acquires a frame and treats it as damaged; the already-copied frame is
  kept for the capture call.

### 2.5 Capture → encoder frame queue

- `recorder/frame_queue.c` is a bounded queue (depth `8`) of recorder-owned
  `AVFrame`s. It is portable and unit-tested independently of Windows.
- **Capture thread** (WGC/DXGI) does capture → scaler → GPU copy into a
  recorder-owned `AVFrame` → enqueue. It never calls
  `avcodec_send_frame`/`avcodec_receive_packet`, appends to the replay buffer
  or performs disk I/O.
- **Encoder thread** owns send/receive, the EAGAIN retry (bounded at 10 s),
  replay append and the writer-queue push. Capture therefore keeps running
  while the encoder or muxer is busy.
- Queue overflow drops the oldest frame and bumps the encoder-queue drop
  counter. In CFR the encoder fills the resulting gap with duplicate frames,
  so the output timeline stays contiguous.
- The WGC frame pool uses 6 buffers. A frame id identifies damage, the
  capture texture is released right after the GPU copy, and the recorder
  reuses pooled `AVFrame`s instead of allocating per frame.

### 2.6 Packet writer queue

- `packet_queue.c` is a bounded queue (`4096` packets / `256 MiB`) that moves
  muxing and disk writes to the encoder writer thread.
- `gsr_packet_queue_push()` uses a zero timeout and does not take
  `file_write_mutex`; it drops the oldest packet instead of stalling the
  encoder thread. Dropped packets are counted and exposed through metrics.
- Shutdown is drain-safe: `shutdown()` stops new pushes, `flush()` waits for
  the queue to empty before trailers, and the writer thread exits only after
  draining.

### 2.7 Frame pacing and CFR timeline

- `frame_pacing.c` computes the next deadline from the monotonic frame clock
  instead of rounding milliseconds or busy-spinning.
- **CFR has no catch-up cap.** `gsr_frame_pacing_compute()` returns every
  missed slot as `frames_to_encode`, `frames_to_skip` is always `0`, and
  `gsr_cfr_timeline_plan()` reports the remaining PTS gap so the encoder
  duplicates the previous frame for each slot. 45/50/60 fps capture
  simulations and a 45 fps source all produce 60/1 output with 16.67 ms PTS
  deltas and no holes. The old cap could leave 50–200 ms holes.
- VFR and `-fm content` never duplicate frames; content mode only uses a short
  yield before polling capture again.
- Tested at 60/144/240 Hz, paused, VFR and `-fm content` modes.

### 2.8 MMCSS and metrics

- `platform_thread_begin_mmcss()` registers capture/audio threads with MMCSS
  task names (`Capture`, `Audio`, `Games`, `Video`) and raises them to
  `AVRT_PRIORITY_HIGH`. It deliberately does **not** use realtime priority:
  starving the compositor causes dropped frames and input lag.
- `perf_metrics.c` keeps lock-free counters for captured/encoded/duplicate
  frames, encoder-queue depth and drops, maximum catch-up, timeline skips,
  writer drops, capture/scaler/encode/mux time and writer queue depth. With
  `-verbose`, the recorder logs one line per second (`captured`, `encoded`,
  `dup`, `eq_drop`, `max_catchup`, `skips`, `eq`, `writer_drops`, `wq`, and
  stage timings).

---

## 3. Video encoding (`core/src/encoder/video/`)

Hardware encoding uses D3D11 textures with this selection order:

1. **NVENC** (NVIDIA): H.264, HEVC and AV1; 8/10-bit output.
2. **AMF** (AMD): H.264/HEVC/AV1 on Radeon.
3. **QSV** (Intel): H.264/HEVC/AV1/VP9 on Arc/Iris Xe.
4. **MediaFoundation (MF)**: native Windows fallback.
5. **libx264 / CPU**: software fallback (`-encoder cpu`, `h264_software`).

`win_encoder_settings.c` adds vendor low-latency options (NVENC `p1`/`p2` and
`tune ll`, zero lookahead; AMF ultralowlatency and shallow async depth; QSV
low-power/async depth; MF veryfast). `souris_win_encode.c` maps SourisGSR
codec names to FFmpeg encoders and reports unavailable hardware cleanly.

---

## 4. Audio engine (`core/src/souris_win_audio_wasapi.cpp`)

- **System audio**: WASAPI loopback (`IAudioClient`, `eRender` + loopback) at
  the native mix format; resampled to the recording format.
- **Microphone**: default or named capture endpoint.
- **Per-app audio**: Windows 10/11 process loopback
  (`ActivateAudioInterfaceAsync`, `AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK`)
  targeting `TargetProcessId`; no injection or hooks.
- **DSP**: recording-only 0–200% gain, brickwall limiter at -1 dBFS and
  post-fader dBFS VU. The Windows mixer is never modified.
- **Lifetime**: a `CoInitGuard` pairs every `CoInitializeEx` with
  `CoUninitialize` on all return paths. Async process-loopback activation holds
  an extra handler reference if the 5 s wait times out, so COM cannot call into
  freed memory after the caller gives up.

---

## 5. Overlay and Instant Replay (`overlay/`)

- `sgsr-ui.exe` is a Win32 layered, click-through, topmost HUD. Closed overlays
  are hidden with `SW_HIDE`; no persistent fullscreen layered window remains.
- **Tray**: `Shell_NotifyIconW` icon with command queue.
- **Hotkeys**: `RegisterHotKey` on a message-only window (`Alt+Z`, `Alt+F9`,
  `Alt+F10`, `Alt+Shift+F10`, `Alt+F12`). No low-level keyboard/mouse hooks.
- **Notifications**: small `WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW` layered
  toasts that do not steal focus.

### 5.1 Instant Replay capture picker

- On Windows, `ask_capture_source_on_start` defaults to **true**. The Win32
  picker (`CaptureSourcePicker.cpp`) lists monitors (`monitor:<device>`) and
  real top-level windows (`window:<hwnd>`), filtering the overlay itself,
  cloaked/tool/zero-size windows.
- The picker appears only on an **explicit user activation** (overlay button,
  hotkey or tray). Automatic startup, game-launch starts and post-save restarts
  reuse the previous target and never interrupt with a dialog.
- The setting can be disabled in Instant Replay settings; the configured
  capture target is then used directly. Cancel keeps the previous target and
  shows “Instant Replay was canceled”.
- The Win32 region selector (`RegionSelectorWin.cpp`) supports drag-rectangle
  and window-under-cursor selection for `-w region` / `-w window`.

### 5.2 Continuous replay buffer

- Instant Replay is a continuous ring buffer (`-r <seconds>`, RAM or disk).
- Saving a clip snapshots the buffer; by default it **does not restart** the
  buffer, so the timeline keeps running across saves.
- `Restart replay on save` (`restart_replay_on_save`) is opt-in and inserts a
  new buffer start (a short gap) after each save.
- Multiple saves may be in flight; the engine queues them FIFO and reports
  each completed path through `SGSR_EVENT_REPLAY_SAVED`.

---

## 6. Settings behaviour

- **Framerate Auto = CFR on Windows**: the Windows overlay resolves the
  **Auto** framerate option to **Constant (CFR)** at the selected FPS (verified
  60/1, 16.67 ms PTS). Constant timestamps keep players from juddering on
  uneven WGC delivery. **Variable (VFR)** remains an explicit choice for
  smaller files; Linux keeps Auto as VFR. CLI `-fm` accepts `cfr`, `vfr` or
  `content` (use `-fm cfr` for constant), and the SDK can pass
  `FramerateMode::Cfr`.
- **Content mode and readback**: only `-fm content` uses the 64×40 WGC
  fingerprint to skip static frames. Normal CFR/VFR records every delivered
  frame without a per-frame GPU fingerprint readback.
- **Live immediately**: recording-only volume sliders (`sgsr_set_volumes` /
  IPC `set-volumes`), tray visibility, notifications, overlay/hotkey toggles
  that are re-read by the UI.
- **Next session**: codec, container, bitrate/quality, FPS/framerate mode,
  resolution/scaler/CAS, pixel format/color range, audio codec/tracks, replay
  storage/time and capture target. The UI says: “Video settings saved. Changes
  apply when recording, Instant Replay or streaming starts again.”
- **Resolution checkbox**: “Change video resolution” is authoritative. An
  unchecked box (including the Native preset) emits no `-s`, even if a preset
  was previously selected. `resolve_change_video_resolution()` also keeps old
  configs/tests working when the widget is absent.
- **Atomic config**: Windows writes `config.json` to a sibling temp file and
  replaces it with `MoveFileExW`, so readers never see partial JSON.
- **Screenshot profile**: screenshots have their own scaler/CAS, image
  resolution checkbox, quality, format, cursor and save-directory settings;
  they never borrow the record page’s scaler/resolution.
- **Full range**: `color_range=full` selects full-range output in the D3D11
  VideoProcessor and encoder color metadata; `limited` remains the default.

---

## 7. Concurrency, C ABI v3 and SDK lifecycle

### 7.1 ABI v3

`include/souris_gsr.h` defines `SGSR_API_VERSION 3`, with
`sgsr_start_ex(config, config_size, out)` as the preferred start entry point:

- `config_size` is `sizeof(sgsr_config)` at the caller.
- Fields beyond `config_size` are zero-filled (forward compatible).
- A size smaller than the v1 prefix is rejected with `SGSR_ERR_INVALID_ARG`.
- `sgsr_start()` is a compatibility wrapper passing `sizeof(sgsr_config)`.

v3 also exposes replay-recording controls (`start/stop/toggle_replay_recording`)
and `sgsr_query_info()`.

### 7.2 One engine per process

The Windows D3D11 capture handoff is process-global, so a second `sgsr_start*`
returns `SGSR_ERR_ALREADY_RUNNING`. Stops are idempotent and released in the
last handle reference.

### 7.3 Handle registry and lifecycle

- Started handles live in a registry (`SGSR_MAX_HANDLES`) with magic,
  refcount and `closing` flags. Every public control revalidates the handle, so
  stale/double-stop pointers return `SGSR_ERR_NOT_RUNNING` instead of
  use-after-free.
- `sgsr_stop()` removes the handle from the registry, stops the recorder, then
  waits (bounded) for in-flight calls to drop their references. No event is
  delivered after `stop()` returns.
- Pause/resume/volumes/save/screenshot are serialized through the control
  mutex; `set_volumes()` uses atomics for hot changes. All controls are
  thread-safe.

### 7.4 Callback reentrancy rule

Event callbacks run on the engine worker thread. A thread-local “in callback”
flag makes lifecycle calls from a callback (`stop`, `pause`, `save`,
`screenshot`, volumes, replay controls) return `SGSR_ERR_INVALID_ARG` instead
of deadlocking. Callbacks must be thread-safe and should hand work to another
thread/event loop.

### 7.5 Screenshots and replay saves

- Screenshots are serialized by their own mutex (not the control mutex) and
  have a **5 s** capture deadline, so a stalled compositor/capture cannot hang
  the UI or block `stop()`.
- Replay saves are queued (up to 8 pending) and correlated FIFO with completion
  events. Saving never implicitly restarts the buffer.
- The Rust SDK serializes controls in its own lifecycle mutex; the Tauri plugin
  additionally serializes `start`/`stop` with a state lifecycle mutex and
  never holds the state mutex while the C engine joins threads.

### 7.6 IPC and RPC

- `gsr_ipc` uses local AF_UNIX sockets on Windows; socket types are
  `uintptr_t` (never truncated to `int`).
- Clients are non-blocking; receive timeouts are 5 s, partial/fragmented
  requests are reassembled, and deferred replies (stop/save replay) are
  correlated by request id. Shutdown wakes clients and no completion is posted
  after shutdown starts.
- Overlay RPC uses 1 s connect/write timeouts and handles partial writes.
- `sgsr-cli` speaks the same JSON protocol on Windows.

### 7.7 Strings and paths

- Public config/event paths are UTF-8. Conversion to UTF-16 happens only at
  Win32 call boundaries (`MultiByteToWideChar`/`WideCharToMultiByte`).
- Recorder output directory creation uses the `\\?\` prefix for long paths.
- `WinPath.hpp` normalizes mixed separators, drive roots, UNC shares,
  `..` components and “This PC” without losing Unicode/spaces.
- The C ABI rejects interior NUL bytes and over-long paths; the Rust SDK maps
  non-UTF-8 paths to `InvalidArg`.

---

## 8. Build and test

Prerequisites and exact commands are in
[`docs/book/src/build-windows.md`](book/src/build-windows.md). Summary:

```powershell
powershell -ExecutionPolicy Bypass -File packaging/windows/build_dist.ps1
meson test -C build-win/core --print-errorlogs
meson test -C build-win/overlay --print-errorlogs
cargo test --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml
$env:SOURIS_GSR_LIB_DIR = "build-win/core"
cargo test --features ffi --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml
cargo test --manifest-path sdk/rust/tauri-plugin-souris-gsr/Cargo.toml
```

Expected counts on the current tree: **19 core**, **5 overlay**, **13 Rust mock**,
**20 Rust FFI**, **4 Tauri** tests, plus CLI smoke checks and the
`tools/test-cfr-pipeline.ps1` end-to-end CFR check.

### 8.1 Test matrix

| Suite | Coverage |
| --- | --- |
| `test-gain`, `test-scaler`, `test-volparse` | Offline gain/DSP, scaler and `vol=` parsing |
| `test-recorder-timing`, `test-perf-metrics` | 60/144/240 Hz pacing, CFR timeline, counters |
| `test-frame-queue` | Bounded capture→encoder queue, stall drops, CFR timeline gaps |
| `test-packet-queue` | Bounded writer queue, backpressure, drops, shutdown |
| `test-capture-win`, `test-encoder-win` | WGC pool/frame-id damage, DXGI/scaler, encoder selection |
| `tools/test-cfr-pipeline.ps1` | 1080p60 CFR E2E: 60/1 and 16.67 ms PTS under CPU load |
| `test-audio-wasapi`, `test-cli-parity` | WASAPI lifetime/loopback, Windows CLI flags |
| `test-c-abi-layout`, `test-c-abi-concurrency`, `test-c-abi-v3` | ABI layout, `sgsr_start_ex`, registry, reentrancy |
| `test-replay-disk-race`, `test-ipc-stress`, `test-platform` | Replay clone/append, IPC fragmentation, platform init races |
| Overlay tests | Overlay hotkeys/tray, `WinPath`, `RecorderArgs`, picker, config roundtrip |
| Rust mock/FFI/Tauri | Builder/Send+Sync/serialization, linked engine, lifecycle mutex |

See [`docs/CONCURRENCY_TESTING.md`](CONCURRENCY_TESTING.md) for
PageHeap/Application Verifier/ASan/TSan instructions and
[`tools/benchmark-win.ps1`](../tools/benchmark-win.ps1) for the 10-minute
1080p60 recording benchmark with ffprobe statistics.

---

## 9. Known limitations

- **WGC damage fingerprint (content mode)**: WGC has no dirty-rect API. Only
  `-fm content` uses the 64×40 hash, which can miss very small changes and
  costs a GPU downscale/readback. Normal CFR/VFR records every delivered frame
  and does no fingerprint readback.
- **DXGI cursor shapes**: only `DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR` is
  composed; monochrome/masked cursors are not drawn in DXGI fallback capture.
- **Multi-source staging**: single-source WGC/DXGI capture can use the
  same-device path; multiple simultaneous `-w a|b` sources still compose
  through staging copies.
- **Process waits are synchronous**: overlay waits for helper/recorder
  processes on the calling thread (capped at 5 minutes). A stuck child can
  still delay that UI action, though it cannot block forever.
- **Per-frame D3D11 texture allocation**: FFmpeg's D3D11VA fixed pool is
  rejected by this driver, so every damaged WGC frame still calls
  `av_hwframe_get_buffer` and allocates a texture. `AVFrame`/queue allocations
  are pooled and duplicates reuse references, but the texture allocation is
  not eliminated.
- **Async pipeline is Windows-only**: Linux keeps the synchronous
  capture/encode path. The encoder EAGAIN retry has a 10 s safety bound; a
  frame is dropped only if the encoder stays blocked past it.
- **Queue drops**: a stalled disk can overflow the bounded writer queue, and a
  slow encoder can overflow the depth-8 capture→encoder queue. The oldest
  entry is dropped and counted rather than stalling capture; CFR fills encoder
  gaps with duplicates. Check the `-verbose` `eq`/`eq_drop`/`writer_drops`/
  `wq` fields.
- **WGC picker focus**: Windows can refuse foreground activation from a
  background process; the picker uses a visible owner and
  `AllowSetForegroundWindow`, but locked-down desktops may still show it behind
  other windows.

---

## 10. Distribution and code signing

For public distribution, sign `sgsr.exe`, `sgsr-cli.exe`, `sgsr-ui.exe` and
`souris_gsr_shared-6.dll` with an Authenticode EV/OV certificate
(SHA-256 + RFC 3161 timestamp) to establish SmartScreen/anti-cheat publisher
reputation.
