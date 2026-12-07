# Getting Started

## Quick record (Wayland)

```sh
sgsr -w portal -f 60 -a default_output -o video.mp4
```

Stop with `Ctrl-C` or `pkill -SIGINT -f "^sgsr"`.

## Quick record (Windows 11)

```powershell
# List monitor device names such as \\.\DISPLAY1 and window targets.
.\sgsr.exe --list-capture-options

# Primary monitor / a specific monitor.
.\sgsr.exe -w monitor:\\.\DISPLAY1 -f 60 -a default_output -o "$env:USERPROFILE\Videos\clip.mp4"

# Individual window by HWND (or title), and the native picker fallback.
.\sgsr.exe -w window:123456 -f 60 -a default_output -o clip.mp4
.\sgsr.exe -w portal -f 60 -a default_output -o clip.mp4

# Overlay/tray/hotkeys (Alt+Z overlay, Alt+F9 record, Alt+F10 save replay).
.\sgsr-ui.exe
```

`-w portal` on Windows is a CLI fallback that opens the native WGC
screen/window picker. The overlay normally opens its own Win32 picker instead
(see Instant Replay below). Use `Ctrl-C` to stop a CLI recording.

**Framerate on Windows:** in the overlay, **Auto** means **Constant (CFR)**
at the selected FPS (60/1, 16.67 ms PTS) for smooth playback. CFR keeps a
contiguous timeline: when a capture slot is missed, the previous frame is
duplicated for that slot instead of skipping PTS (so 45/50/60 fps delivery
all yield 60/1 with 16.67 ms deltas). **Variable** is opt-in and emits only
the frames WGC delivered; choose it only if smaller VFR files matter. On the
CLI use `-fm cfr` or `-fm vfr` explicitly; Linux keeps Auto → VFR.

## List devices

```sh
sgsr --list-capture-options
sgsr --list-audio-devices
sgsr --list-application-audio
sgsr --info
```

On Windows the same flags work with `sgsr.exe`; `--list-capture-options`
prints `screen`, `window`, `focused`, `region`, `portal` (when WGC is
available) and the enumerated monitors.

## Replay

```sh
sgsr -w portal -f 60 -r 60 -c mp4 -o ~/Videos
pkill -SIGUSR1 -f "^sgsr" # save replay
```

Windows:

```powershell
.\sgsr.exe -w monitor:\\.\DISPLAY1 -f 60 -r 60 -c mp4 `
  -ipc "$env:TEMP\sgsr.sock" -o "$env:USERPROFILE\Videos"
.\sgsr-cli.exe -ipc "$env:TEMP\sgsr.sock" save-replay 30
```

Instant Replay is a **continuous ring buffer** (`-r <seconds>`, RAM or disk).
Saving a clip snapshots it; by default the buffer keeps running and is not
restarted. `-restart-replay-on-save yes` (or the overlay's “Restart replay on
save” setting) makes each save start a new buffer.

In the overlay, pressing the Instant Replay hotkey/button while
`ask_capture_source_on_start` is enabled shows the Windows monitor/window
picker. The picker is only shown for explicit user activation; auto-start,
game-launch and post-save restarts reuse the previous target. Disable the
setting to record the configured target without a dialog.
