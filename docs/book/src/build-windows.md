# Build Windows 11

SourisGSR builds natively on Windows 11 with **Meson + MSVC** and FFmpeg
shared libraries (prebuilt or vcpkg). The result is `sgsr.exe` (recorder),
`sgsr-cli.exe` (IPC/query tool) and `sgsr-ui.exe` (ShadowPlay overlay), plus
`souris_gsr_shared-6.dll` / `libsouris_gsr.a` for the Rust SDK.

Windows 10 is best-effort; Windows 11 22H2+ is the supported target. See
[`../../WINDOWS_PORT.md`](../../WINDOWS_PORT.md) for the architecture.

## Prerequisites

- **OS**: Windows 11 x64 (build 22000+).
- **Compiler**: Visual Studio 2022 with the MSVC v143 toolset and Windows 11
  SDK (WinRT/C++/WinRT, D3D11, DXGI, WASAPI, `windowsapp.lib`).
- **Build tools**: Python 3.10+, `meson`, `ninja`, and `pkg-config`
  (`choco install pkgconfiglite -y`).
- **Rust**: stable `cargo` (1.80+); the Tauri plugin uses Rust 2021.
- **FFmpeg**: shared development build with `avcodec`, `avformat`, `avutil`,
  `swresample`, `avfilter` and `.pc` files. The CI download is
  `ffmpeg-master-latest-win64-gpl-shared`.
- **C++/WinRT**: `cppwinrt` from vcpkg (manifest or
  `vcpkg install cppwinrt:x64-windows`).
- **Overlay**: no external UI dependency checkout is needed on Windows. The
  overlay uses the vendored `overlay/win32_mglpp` backend; upstream
  `mglpp`/`mgl` are only required for the Linux overlay build.

## Environment variables

`packaging/windows/build_dist.ps1` sets the important ones when pointed at a
prebuilt FFmpeg tree, but a manual build needs them in the shell:

```powershell
# Prebuilt FFmpeg tree (contains include\, lib\, bin\)
$env:FFMPEG_ROOT = "C:\ffmpeg"          # script parameter: -FfmpegDir
$env:PKG_CONFIG_PATH = "$env:FFMPEG_ROOT\lib\pkgconfig;$env:PKG_CONFIG_PATH"
$env:INCLUDE = "$env:FFMPEG_ROOT\include;$env:INCLUDE"
$env:LIB = "$env:FFMPEG_ROOT\lib;$env:LIB"
$env:PATH = "$env:FFMPEG_ROOT\bin;$env:PATH"   # runtime DLLs for tests

# vcpkg (cppwinrt); can also be a manifest install under vcpkg_installed\
$env:VCPKG_ROOT = "C:\vcpkg"
$env:INCLUDE = "$env:VCPKG_ROOT\installed\x64-windows\include;$env:INCLUDE"
$env:LIB = "$env:VCPKG_ROOT\installed\x64-windows\lib;$env:LIB"

# Only when the .pc files use a sysroot/absolute Unix prefixes:
# $env:PKG_CONFIG_SYSROOT_DIR = "C:\ffmpeg"

# Rust SDK link step (Meson core build directory):
$env:SOURIS_GSR_LIB_DIR = "C:\proyectos\SourisGSR\build-win\core"
```

`INCLUDE`/`LIB` must point at the same architecture (x64) as the MSVC
environment. `PKG_CONFIG_SYSROOT_DIR` is optional for normal Windows FFmpeg
builds; set it when your `.pc` files were generated for a sysroot and their
`prefix`/`libdir` entries do not resolve on their own.

## Automated build + package

From the repository root in a **x64 Native Tools** prompt:

```powershell
powershell -ExecutionPolicy Bypass -File packaging/windows/build_dist.ps1 `
  -FfmpegDir C:\ffmpeg -VcpkgRoot C:\vcpkg
```

The script configures and builds `build-win/core` and `build-win/overlay`,
runs their Meson tests, builds the Rust SDK with `--features ffi`, and stages
`dist\windows` with the binaries, FFmpeg DLLs, headers, UI assets and helper
tools.

## Manual core build

```powershell
meson setup build-win/core core --vsenv --buildtype=release -Db_vscrt=md `
  -Dportal=false -Dapp_audio=false -Dcapabilities=false -Dsystemd=false `
  -Dnvidia_suspend_fix=false
meson compile -C build-win/core
meson test -C build-win/core --print-errorlogs
```

`-Dportal=false -Dapp_audio=false` are Linux-only features; they keep the
Windows configure deterministic. The Windows build still includes WGC, DXGI,
WASAPI, D3D11 scaling and NVENC/AMF/QSV/MF.

## Overlay build

The Windows overlay uses the vendored `overlay/win32_mglpp` backend, so there
are **no `mglpp`/`mgl` clones or submodules to fetch**. (Upstream `mglpp` is
only needed by the Linux overlay.)

```powershell
meson setup build-win/overlay overlay --vsenv --buildtype=release -Db_vscrt=md
meson compile -C build-win/overlay
meson test -C build-win/overlay --print-errorlogs
```

The overlay produces `sgsr-ui.exe`, the helper tools (`sgsr-ui-cli`,
`gsr-game-tracker`, video player/thumbnailer/metadata/editor) and the Win32
overlay tests.

## Test commands and expected counts

On the current tree the suites report:

| Suite | Command | Expected |
| --- | --- | --- |
| Core | `meson test -C build-win/core --print-errorlogs` | **19 tests** |
| Overlay | `meson test -C build-win/overlay --print-errorlogs` | **5 tests** |
| Rust mock | `cargo test --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml` | **13 tests** (+1 doc-test) |
| Rust FFI | `$env:SOURIS_GSR_LIB_DIR="build-win/core"; cargo test --features ffi --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml` | **20 tests** |
| Tauri plugin | `cargo test --manifest-path sdk/rust/tauri-plugin-souris-gsr/Cargo.toml` | **4 tests** |

The FFI/Tauri commands need `souris_gsr.lib` (or `libsouris_gsr.a`), which
`build.rs` finds in `SOURIS_GSR_LIB_DIR`; it copies the Meson archive to
`souris_gsr.lib` automatically when needed. Keep `%FFMPEG_ROOT%\bin` on
`PATH` so the test executables can load the FFmpeg DLLs.

CLI smoke test:

```powershell
.\build-win\core\sgsr.exe --version
.\build-win\core\sgsr.exe --help
.\build-win\core\sgsr.exe --list-capture-options
.\build-win\core\sgsr-cli.exe --help
```

On a headless CI runner, capture and WASAPI tests may skip cleanly; the
offline gain/scaler/pacing/frame-queue/ABI/IPC/replay tests still run.

End-to-end CFR check (needs an interactive desktop and a hardware encoder):

```powershell
powershell -ExecutionPolicy Bypass -File tools/test-cfr-pipeline.ps1 `
  -Sgsr .\build-win\core\sgsr.exe -Cli .\build-win\core\sgsr-cli.exe `
  -FfmpegDir C:\ffmpeg
```

It records 1080p60 under four CPU hogs, then asserts `r_frame_rate`/
`avg_frame_rate` are 60/1 and every PTS delta is 16.67 ms. Pass `-AllowSkip`
on machines without a desktop/encoder.

## Concurrency and performance checks

- [`../../CONCURRENCY_TESTING.md`](../../CONCURRENCY_TESTING.md): PageHeap,
  Application Verifier, MSVC ASan and Linux ASan/TSan/UBSan recipes for the
  registry, IPC, replay-disk and platform-init stress tests.
- [`../../../tools/benchmark-win.ps1`](../../../tools/benchmark-win.ps1):
  records 1080p60 for a configurable duration and prints ffprobe frame count,
  average FPS, bitrate and color range. Run it elevated with a representative
  game and compare against the `-verbose` `queue`/`drops` metrics.
