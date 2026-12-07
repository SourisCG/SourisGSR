# SDK Rust

Crate `souris-gsr-sdk` (GPL-3.0-only, like core). Embeddable recording engine
with zero child processes and stable C ABI v3. The SDK is headless: it never
creates windows, tray icons or notifications (those live in `sgsr-ui`).

## Mock (offline, no link)

```rust
use souris_gsr_sdk::{Recorder, Source, BitrateMode, FramerateMode, Tune, PixelFormat};

let rec = Recorder::builder()
    .source(Source::portal())
    .fps(60)
    .output("video.mp4")
    .bitrate_mode(BitrateMode::Vbr)
    .framerate_mode(FramerateMode::Cfr)
    .tune(Tune::Quality)
    .pixel_format(PixelFormat::Yuv420)
    .audio_inputs(vec!["default_output|vol=80".into()])
    .mic_volume(90)
    .system_volume(80)
    .on_event(|e| println!("event: {e:?}"))
    .start()?;

rec.stop()?;
```

Run the 13 mock tests:

```sh
cargo test --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml
```

## Engine (real C ABI v3, ffi)

```rust
let eng = Recorder::builder()
    .source(Source::monitor("screen"))
    .output("rtmp://live/test") // streaming auto-detect
    .replay(std::time::Duration::from_secs(300))
    .start_engine()?;

eng.set_volumes(80, 90, 100)?;
eng.screenshot(std::path::Path::new("shot.jpg"))?;
eng.start_replay_recording()?;
eng.save_replay(std::path::Path::new("clip.mp4"))?;
eng.stop_replay_recording()?;
eng.stop()?;
```

- `Source::{monitor,window,window_hwnd,portal,region,focused}` → `RawSource`
  v3. On Windows use `Source::window_hwnd(hwnd)` or
  `Source::monitor("monitor:\\\\.\\DISPLAY1")`; `Source::portal()` opens the
  native WGC picker at start.
- `list_video_sources()`, `list_windows()`, and `list_audio_devices()` query
  the C ABI.
- `Event::Started { path }` and `Event::Stopped { path }` carry output paths.
  `Event::ReplaySaved { path }` fires when a queued save completes.
- Replay controls: `start_replay_recording()`, `stop_replay_recording()`,
  `toggle_replay_recording()`.
- Thread-safe events via the C trampoline: `Started`, `Stopped`, `Paused`,
  `Resumed`, `ReplaySaved`, `FrameDropped`, `LevelMeter`, `Error`.

### Lifecycle rules

- **ABI v3** (`SGSR_API_VERSION == 3`). The SDK calls
  `sgsr_start_ex(config, sizeof(config), out)`, which validates the size
  prefix, zero-fills fields newer than the caller's struct and rejects sizes
  smaller than the v1 prefix. `sgsr_start()` remains a compatibility wrapper.
- **One engine per process**: a second start returns
  `SGSR_ERR_ALREADY_RUNNING` (the Windows D3D11 capture handoff is
  process-global).
- **No lifecycle calls from callbacks**: `stop`, `pause`, `resume`, `save`,
  `screenshot`, `set_volumes` and replay controls return
  `SGSR_ERR_INVALID_ARG` when called inside an event callback. Hand work to
  another thread or event loop.
- **Thread-safe controls**: `Engine` is `Send + Sync`; controls are serialized
  internally. `stop()` is idempotent, waits for in-flight calls and guarantees
  no event is delivered after it returns.
- **UTF-8**: config/output/replay paths and strings are UTF-8; interior NUL
  bytes and non-UTF-8 paths are rejected with a typed error. Windows converts
  to UTF-16 only at Win32 boundaries.
- **Screenshots** are serialized and bounded by a 5 s capture deadline;
  replay saves are queued FIFO, so multiple saves can be in flight.

### FFI build and test on Windows

```powershell
# Build the static engine in Meson first (see build-windows.md), then:
$env:SOURIS_GSR_LIB_DIR = "C:\proyectos\SourisGSR\build-win\core"
$env:PATH = "C:\ffmpeg\bin;$env:PATH"   # FFmpeg DLLs for the test runner
cargo test --features ffi --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml
```

On Windows `build.rs` links `souris_gsr.lib` and copies Meson's
`libsouris_gsr.a` to that name when needed. The FFI suite currently reports
**20 tests** (13 mock + 7 ABI/engine). Without `SOURIS_GSR_LIB_DIR`,
`cargo check --features ffi` still type-checks without linking.

## Tauri plugin

The `tauri-plugin-souris-gsr` crate wraps the engine in Tauri v2 commands
(`start_recording`, `stop_recording`, `save_replay`, `take_screenshot`,
pause/resume, live volumes, replay controls).

- A `lifecycle` mutex serializes `start`/`stop` against other starts, so
  concurrent commands cannot create two engines.
- The state mutex is released before the C engine joins its threads in
  `stop_recording`, avoiding a UI deadlock.
- `ReplaySaved` is emitted as `sourisgsr://replay-saved` only from the engine
  completion callback.
- Run the 4 plugin tests:

```powershell
$env:SOURIS_GSR_LIB_DIR = "C:\proyectos\SourisGSR\build-win\core"
cargo test --manifest-path sdk/rust/tauri-plugin-souris-gsr/Cargo.toml
```
