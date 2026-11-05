# SDK Rust

Crate `souris-gsr-sdk` (GPL-3.0-only, like core). Embeddable recording engine with zero child processes and stable C ABI v3.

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

Run tests:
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

- `Source::{monitor,window,window_hwnd,portal,region,focused}` → `RawSource` v3.
- `list_video_sources()`, `list_windows()`, and `list_audio_devices()` query C ABI.
- `Event::Started { path }` and `Event::Stopped { path }` accurately carry output file paths.
- Replay recording controls: `start_replay_recording()`, `stop_replay_recording()`, `toggle_replay_recording()`.
- Thread-safe events via C trampoline: `Started`, `Stopped`, `Paused`, `Resumed`, `ReplaySaved`, `FrameDropped`, `LevelMeter`, `Error`.
