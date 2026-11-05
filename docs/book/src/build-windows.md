# Build Windows 11

SourisGSR provides native multiplatform support for Windows 11 with full parity to Linux.

## Prerequisites

- **OS**: Windows 11 (64-bit, build 22000 or newer)
- **Compiler**: LLVM (`clang-cl`) or Microsoft Visual C++ (MSVC 2022)
- **Rust Toolchain**: `cargo` 1.80+
- **Build Tools**: `ninja`, `meson`, `python 3.10+`

## Building

### Automated Packaging Script

Run the automated packaging script to build the release binaries and Rust SDK:

```powershell
powershell -ExecutionPolicy Bypass -File packaging/windows/build_dist.ps1
```

The resulting distribution folder `dist/windows` contains:
- `sgsr-cli.exe`: Command-line recorder and query utility.
- `include/souris_gsr.h`: Stable C ABI v3 headers.
- Rust SDK crate artifacts.

### Compiling with Clang-CL manually

```powershell
# Compile sgsr-cli
clang-cl /O2 /I core/include /I include /DSOURIS_WINDOWS /D_CRT_SECURE_NO_WARNINGS `
    core/tools/gsr-cli/main.c `
    core/src/args_parser.c `
    core/src/cli/commands_win.c `
    core/src/souris_win_audio_wasapi.cpp `
    core/src/codec_query/win.c `
    core/src/encoder/video/souris_win_encode.c `
    core/src/souris_scaler.c `
    core/src/utils.c `
    core/src/platform/platform_windows.c `
    core/src/log.c `
    ole32.lib user32.lib shell32.lib ws2_32.lib bcrypt.lib `
    /Fe:sgsr-cli.exe
```

## Running the Strict Test Suite

Every subsystem includes strict unit and integration tests:

```powershell
# 1. Rust SDK Strict Unit & Event Tests
cargo test --manifest-path sdk/rust/souris-gsr-sdk/Cargo.toml

# 2. Windows 11 Diagnostics & Hardware Selftest
clang-cl tools/sgsr-selftest-win.c d3d11.lib dxgi.lib ole32.lib /Fe:tools/sgsr-selftest.exe
.\tools\sgsr-selftest.exe
```
