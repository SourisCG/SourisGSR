# Troubleshooting

## Audio and capture

- **No system volume change?** Expected: volumes are recording-only by design.
- **`app:` unsupported?** Need PipeWire (`pulseaudio_server_is_pipewire`). Pure
  Pulse → `UNSUPPORTED`. On Windows, per-app audio uses WASAPI process
  loopback instead.
- **`vol=` without prior input?** Put `vol=` after an input:
  `"default_output|vol=80"`.
- **Portal lists monitors only?** `xdg-desktop-portal-wlr` is monitors-only
  (backend limit, not ours). Use GNOME/KDE/Hyprland for windows.
- **Screenshot crash fixed:** `sgsr_screenshot` now passes a live `running`
  atomic (was NULL) and enforces a 5 s deadline.
- **Headless CI:** enumerate falls back to screen+portal; engine start returns
  `NoDevice` cleanly.
- **NVIDIA suspend:** install `gsr-nvidia.conf` + reboot (see upstream README).

## Windows Instant Replay picker

- **Picker does not appear.** It is shown only for an **explicit** activation
  (overlay button/hotkey/tray) and only when
  `ask_capture_source_on_start` is enabled (default on Windows). Auto-start,
  game-launch and post-save restarts intentionally reuse the previous target.
  Enable the checkbox in Instant Replay settings.
- **Picker appears behind a game / cannot get focus.** Windows may deny
  foreground changes to a background process. The picker already uses a
  visible owner and `AllowSetForegroundWindow`; try activating the overlay from
  the tray or `Alt+Z` instead of a hotkey injected by another tool, and avoid
  exclusive-fullscreen modes.
- **Canceled the picker.** Nothing starts; the previous capture target is kept
  and a “canceled: no screen or window was selected” notification appears.
  Start again and choose a source, or disable the prompt to use the configured
  target.
- **CLI fallback.** `sgsr.exe -w portal` opens the native WGC screen/window
  picker without the overlay.

## Windows folders, paths and files

- **Hidden/system folders** (`AppData`, `ProgramData`, `$Recycle.Bin`) are
  intentionally listed by the folder chooser. Hidden attributes are not used
  to filter directories.
- **Permission denied** folders show an inline error and keep the previously
  opened directory instead of leaving the pane blank. Pick a readable folder or
  grant access in Explorer.
- **UNC paths** (`\\server\share`) are supported. The chooser stops at the
  share root and then offers *This PC* (the drive list) when navigating up.
- **Unicode, spaces and long paths** are preserved end-to-end. Paths stay UTF-8
  in the UI and convert to UTF-16 only at Win32 calls; output directory
  creation uses the `\\?\` prefix where the OS allows paths ≥ `MAX_PATH`.
- **“This PC” is not a filesystem path.** Pressing *Save* while the drive list
  is visible keeps the previously selected directory instead of writing a
  stale path.

## Windows settings and replay

- **MP4 looks stuttery although the game ran at 60 FPS.** On VFR the output
  uses the timestamps of the frames WGC actually delivered, so uneven delivery
  makes players repeat/drop frames even when the game was smooth. Select
  **Constant** (or **Auto**, which is CFR in the Windows overlay) at 60 FPS,
  or pass `-fm cfr` on the CLI. The previous CFR catch-up cap skipped missed
  slots and could leave 50–200 ms holes; the current pipeline encodes every
  missed slot as a duplicate and keeps a contiguous 60/1 timeline at
  16.67 ms PTS. If a game still stutters, run with `-v yes` and compare
  `captured` vs `encoded` (plus `dup`, `eq`, `eq_drop`, `skips`,
  `writer_drops`): a large `dup` count with `captured` < target means the
  source/compositor is slow, while a full `eq` and `eq_drop` mean the encoder
  is the bottleneck. Use **Variable** only when smaller VFR files matter.
- **`-fm content` behaves differently.** Content mode keeps the WGC 64×40
  fingerprint and skips static frames; normal CFR/VFR records every delivered
  frame and avoids the per-frame readback. Do not use content mode for gameplay.
- **Video settings changed nothing while recording.** Codec, container,
  bitrate/quality, FPS, resolution/scaler/CAS, pixel format/color range, audio
  codec/tracks and replay storage apply to the **next** recording, replay or
  stream session. The UI confirms this. Volume sliders and other live controls
  still apply immediately.
- **Resolution preset ignored / always rescaled.** The “Change video
  resolution” checkbox is authoritative. If it is unchecked (including the
  Native preset), no `-s` is passed even if a preset is highlighted. Check the
  box to force the selected/custom resolution.
- **Saved clip stops the replay buffer.** By default Instant Replay is a
  continuous ring buffer and saving does **not** restart it. If
  “Restart replay on save” (`-restart-replay-on-save yes`) is enabled, each save
  begins a new buffer and may leave a short gap.
- **Washed-out or crushed colors.** Match the color range to the content:
  `limited` (default) for typical video, `full` for full-range sources. The
  D3D11 scaler applies the range in the VideoProcessor and the encoder writes
  the matching metadata. Changing it requires a new session.
- **Config was reset/truncated after a crash.** Windows saves `config.json`
  atomically via a temp file + `MoveFileExW`; keep the `sgsr-ui` process from
  writing concurrently with an external editor.

## Windows performance and jitter

- **Recording stutters under load.** Run with `-verbose` (`-v yes`) and look
  at the once-per-second line: `captured`/`encoded`/`dup`, encoder queue
  `eq`/`eq_drop`, writer queue `wq`/`writer_drops`, and
  `capture/scaler/encode/mux` milliseconds. A full `eq` with `eq_drop` means
  the encoder cannot keep up; a growing `wq` with `writer_drops` means
  disk/network is the bottleneck.
- **Packet/encoder queue drops.** The writer queue (4096 packets / 256 MiB)
  and the capture→encoder queue (depth 8) both drop the oldest entry rather
  than stalling capture. CFR duplicates the missing slot, so playback stays
  contiguous. Record to a faster local SSD, avoid slow network shares, lower
  bitrate/FPS or resolution, and prefer hardware NVENC/AMF/QSV over CPU.
- **Frame pacing backlog.** CFR has no catch-up cap: every missed slot is
  encoded as a duplicate, so persistent `dup` means the machine cannot sustain
  the selected FPS/resolution. VFR/content never duplicate frames; use their
  `captured` vs `encoded` rates instead.
- **CPU/GPU load.** Close overlays/capture tools, update GPU drivers, try
  `-encoder gpu`, QSV `-low-power`, or a lower preset. MMCSS raises capture and
  audio priority but deliberately avoids realtime priority so the compositor
  and input stay responsive.
- **Benchmark and compare.** Use
  [`tools/benchmark-win.ps1`](../../../tools/benchmark-win.ps1) for a
  1080p60 run with ffprobe frame/bitrate/color-range stats.

## Concurrency, SDK and IPC

- **`SGSR_ERR_ALREADY_RUNNING`.** Only one embedded engine may run per process.
  Stop the previous engine before starting another.
- **`SGSR_ERR_INVALID_ARG` from a callback.** Lifecycle calls made inside an
  event callback are rejected by design to prevent deadlocks. Dispatch them to
  another thread/event loop.
- **Screenshot times out / returns an error.** A screenshot needs a live
  capture frame and is bounded at 5 s. Ensure the capture target is still valid
  and not minimized/closed.
- **Replay save path missing.** Saves are queued FIFO and each completion
  carries its own path; wait for `ReplaySaved`/`gsr-cli save-replay` to return
  instead of assuming the first path belongs to the latest request.
- **IPC client hangs or gets “already being handled”.** Windows IPC uses
  AF_UNIX with receive timeouts and request-id correlation. Only one deferred
  save/stop of each type may be pending; wait for its reply.
- **Concurrency regressions.** Run the stress suites described in
  [`../../CONCURRENCY_TESTING.md`](../../CONCURRENCY_TESTING.md)
  (`test-c-abi-concurrency`, `test-replay-disk-race`, `test-ipc-stress`,
  `test-platform`) and use PageHeap/Application Verifier or ASan recipes there.
