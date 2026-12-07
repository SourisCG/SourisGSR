# Concurrency & lifecycle testing

The Windows port added several stress tests. They run as part of
`meson test -C <builddir>`; this page documents how to run them with extra
memory/thread instrumentation.

## Core tests added

| Test | What it covers |
| --- | --- |
| `test-c-abi-layout` | `sgsr_config`/`sgsr_event` offsets (`_Static_assert`), `sgsr_start_ex` size prefix |
| `test-c-abi-concurrency` | handle registry, invalid/stale handles, concurrent controls, idempotent `stop`, callback reentrancy, no events after `stop` |
| `test-replay-disk-race` | disk replay buffer append vs clone/iterate (packet-array realloc) |
| `test-ipc-stress` | fragmented writes, concurrent IPC clients, correlated replies, clean shutdown |
| `test-platform` | QPC/WSA/ctrl-handler init races (`concurrent_platform_init`) |

The C ABI lifecycle test brings up the real engine when capture is available
and exits with a skip message otherwise, so it is safe on headless CI.

## Windows: PageHeap / Application Verifier

PageHeap catches use-after-free in the engine and IPC paths:

```powershell
gflags /p /enable test-c-abi-concurrency.exe /full
gflags /p /enable test-ipc-stress.exe /full
gflags /p /enable test-replay-disk-race.exe /full
# run them from the meson build directory with the FFmpeg DLLs on PATH
.\test-ipc-stress.exe
gflags /p /disable test-c-abi-concurrency.exe
gflags /p /disable test-ipc-stress.exe
gflags /p /disable test-replay-disk-race.exe
```

Application Verifier ("Basics" + "Heaps") is a GUI alternative. Both require
the debug build of the CRT (`-Dbuildtype=debug`) and `gflags.exe` from the
Windows SDK Debugging Tools.

MSVC ASan can be used for the C core when the toolchain ships the runtime:

```powershell
meson setup build-asan core --vsenv -Dbuildtype=debug `
  -Dc_args=/fsanitize=address -Dcpp_args=/fsanitize=address
meson compile -C build-asan
meson test -C build-asan --print-errorlogs
```

Windows ASan does not instrument C++ WinRT/D3D11 COM boundaries; PageHeap is
still the primary tool for the engine.

## Linux: ASan/UBSan and TSan

CI runs both configuration in the `linux-sanitizers` job:

```sh
meson setup build-asan -Db_sanitize=address,undefined -Dcapabilities=false -Dsystemd=false
meson compile -C build-asan
ASAN_OPTIONS=detect_leaks=0 meson test -C build-asan --print-errorlogs

meson setup build-tsan -Db_sanitize=thread -Dcapabilities=false -Dsystemd=false
meson compile -C build-tsan
TSAN_OPTIONS=halt_on_error=1 meson test -C build-tsan --print-errorlogs
```

TSan and ASan must use separate build directories. Capture/GPU tests may be
skipped when no display/GPU is present; the registry, IPC, replay-disk and
platform tests still run.
