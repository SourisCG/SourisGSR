# Architecture

SourisGSR is a unified multiplatform recording engine with the same user
experience on Linux and Windows 11:

```text
core/  CLI + AV pipeline (FFmpeg / D3D11) + gsr_capture vtable
  Linux:
    portal.c / pipewire_video.c   Wayland picker + PipeWire DMA-BUF sharing
    pipewire_audio.c              per-app combined sink
  Windows 11:
    src/capture/win/wgc.cpp       Windows.Graphics.Capture (windows & monitors)
    src/capture/win/dxgi.cpp      DXGI Desktop Duplication monitor fallback
    src/capture/win/d3d11_scaler  GPU scaler, CAS, NV12/P010, content-mode hash
    src/souris_win_audio_wasapi   WASAPI system loopback, mic, & per-app audio
    src/encoder/video/d3d11.c     D3D11 frame handoff + CPU/staging fallback
    src/encoder/video/souris_win_encode.c  NVENC/AMF/QSV/MF mapping
    src/recorder/win_encoder_settings.c    vendor low-latency option tables
  Common:
    audio_capture.c               gain (souris_gain.h) + VU peak + limiter
    recorder.c                    set_volumes (atomic) + get_audio_level
    recorder/frame_pacing.c       deadline math + gsr_cfr_timeline_plan
    recorder/frame_queue.c        bounded capture->encoder queue (depth 8)
    recorder/perf_metrics.c       stage/queue/duplicate/skip counters
    encoder/packet_queue.c        bounded writer queue (drops oldest on stall)
    encoder/encoder.c             writer thread + flush/shutdown drain
    cli/ipc.c + sgsr-cli           stop/pause/save-replay/set-volumes
    souris_gsr.c                  C ABI v3 engine (worker + level threads)
include/souris_gsr.h              stable ABI v3 (config, replay controls, info)
overlay/ ShadowPlay UI            Alt+F9/F10/F12 HUD & tray icon (X11/Wayland/Win32)
  include/RecorderArgs.hpp        pure argument builder shared by record/replay
  include/CaptureSourcePicker.hpp Win32 monitor/window picker for Instant Replay
  include/WinPath.hpp             UTF-8 path normalize/join/parent + UTF-16 edges
  src/RegionSelector/RegionSelectorWin.cpp  Win32 region/window selector
sdk/rust  souris-gsr-sdk          Idiomatic Rust SDK with pure C ABI trampoline
```

## Subsystem highlights

- `souris_gain`: `percent_to_gain`, `apply_u8/s16/s32/s64/flt/dbl(+p)`,
  `resolve`, `is_mic`, brickwall limiter.
- `sgsr_start` mirrors `cli/main.c run()/record()` (same parsers, windowing and
  audio tracks). New code should use `sgsr_start_ex(config, config_size, out)`;
  it zero-fills unknown trailing fields and validates the v1 prefix.
- `sgsr_enumerate_video_sources` queries real DRM/X11 monitors on Linux and
  `EnumDisplayMonitors` on Windows.
- `sgsr_enumerate_windows` queries active desktop windows for individual
  window capture (WGC `HWND` on Windows, portal/X11 on Linux).
- VU meter: audio thread peak → `recorder_get_audio_level` →
  `sgsr_level_thread` 10 Hz `LEVEL_METER` events.

## Windows capture pipeline

1. `CaptureSourcePicker` chooses `monitor:<device>` / `window:<hwnd>`;
   `RecorderArgs` converts the selection plus settings into the `sgsr`
   argument vector. `WinPath` keeps UI paths UTF-8 and normalizes Windows
   separators, UNC shares and drive roots.
2. `wgc.cpp` or `dxgi.cpp` produces a D3D11 BGRA texture. `d3d11_scaler`
   scales/sharpens and converts to NV12/P010, optionally with full range.
3. `encoder/video/d3d11.c` uses the same capture device for a same-device
   zero-copy `AV_PIX_FMT_D3D11` frame when possible; otherwise it opens a
   shared handle or falls back to staging/CPU upload.
4. On Windows, `frame_queue.c` decouples the two halves. The capture thread
   does WGC/DXGI → scaler → GPU copy into a recorder-owned `AVFrame` →
   enqueue; it never calls `avcodec_send_frame`/`receive_packet`, appends to
   replay or touches disk. A dedicated encoder thread runs send/receive,
   retries EAGAIN (10 s bound), appends to replay and pushes packets.
   Queue overflow drops the oldest frame.
5. `frame_pacing.c` decides when to capture/duplicate. CFR never skips a PTS
   slot: `gsr_cfr_timeline_plan()` reports the gap and the encoder duplicates
   the previous frame for each missed slot, keeping a contiguous 16.67 ms
   timeline. VFR/content do not duplicate.
6. `perf_metrics.c` aggregates capture/scaler/encode/mux time, encoder and
   writer queue depth, duplicate frames, maximum catch-up, timeline skips and
   drops. `-verbose` prints the once-per-second report.

The async queue/encoder split is **Windows-only** for now; Linux keeps the
synchronous capture/encode loop. `frame_queue.c` and the CFR timeline helper
are portable and covered by unit tests on both platforms.

## Comparison with OBS/GSR

- OBS counts duplicated frames in its `video_sleep` path and keeps a separate
  GPU encoder queue, so capture and encode are decoupled similarly.
- GSR on Linux has no CFR catch-up cap: it encodes duplicates rather than
  leaving PTS holes.
- Medal/ShadowPlay equivalents are proprietary or hardware-specific and are
  not a reference implementation here.

## Concurrency and lifecycle

- C ABI v3 uses a handle registry with magic/refcount/`closing` flags. `stop()`
  is idempotent, removes the handle first, then waits for in-flight calls; no
  event fires after `stop()` returns.
- Only one embedded engine may run per process (`SGSR_ERR_ALREADY_RUNNING`).
  Lifecycle calls made from an event callback return `SGSR_ERR_INVALID_ARG`
  instead of deadlocking.
- Screenshots are serialized and bounded by a 5 s deadline; replay saves are
  queued FIFO so multiple saves can complete without losing their paths.
- Windows IPC uses AF_UNIX sockets with non-blocking clients, receive
  timeouts, fragmented-request reassembly and request-id correlation.

Further reading: [`../../WINDOWS_PORT.md`](../../WINDOWS_PORT.md) and
[`../../CONCURRENCY_TESTING.md`](../../CONCURRENCY_TESTING.md).
