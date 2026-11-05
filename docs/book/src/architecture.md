# Architecture

SourisGSR is designed as a unified multiplatform recording engine with identical user experience on Linux and Windows 11:

```text
core/  CLI + AV pipeline (FFmpeg / D3D11) + gsr_capture vtable
  Linux:
    portal.c / pipewire_video.c   Wayland picker + zero-copy
    pipewire_audio.c              per-app combined sink
  Windows 11:
    src/capture/win/wgc.cpp       Windows.Graphics.Capture (windows & monitors)
    src/capture/win/dxgi.cpp      DXGI Desktop Duplication monitor fallback
    src/souris_win_audio_wasapi   WASAPI system loopback, mic, & per-app audio
    src/encoder/video/souris_win_encode.c  NVENC hardware encode + fallbacks
  Common:
    audio_capture.c               gain (souris_gain.h) + VU peak + limiter
    recorder.c                    set_volumes (atomic) + get_audio_level
    cli/ipc.c + sgsr-cli           stop/pause/save-replay/set-volumes
    souris_gsr.c                  C ABI v3 engine (worker thread + level thread)
include/souris_gsr.h              stable ABI v3 (sources, overrides, replay control)
overlay/ ShadowPlay UI            Alt+F9/F10/F12 HUD & tray icon (X11/Wayland/Win32)
sdk/rust  souris-gsr-sdk          Idiomatic Rust SDK with pure C ABI trampoline
```

## Subsystem Highlights

- `souris_gain`: `percent_to_gain`, `apply_u8/s16/s32/s64/flt/dbl(+p)`, `resolve`, `is_mic`, brickwall limiter.
- `sgsr_start` mirrors `cli/main.c run()/record()` (same parsers, windowing, and audio tracks).
- `sgsr_enumerate_video_sources` queries real DRM/X11 monitors on Linux and `EnumDisplayMonitors` on Windows.
- `sgsr_enumerate_windows` queries active desktop windows for individual window capture.
- VU meter: audio thread peak → `recorder_get_audio_level` → `sgsr_level_thread` 10Hz `LEVEL_METER` events.
