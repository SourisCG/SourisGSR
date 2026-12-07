# Windows Concurrency & Performance

The Windows port adds stress coverage and runtime metrics for the recording
pipeline. Full details live in the repository docs:

- [Windows port architecture and limitations](../../WINDOWS_PORT.md)
- [Concurrency & lifecycle testing](../../CONCURRENCY_TESTING.md)
- [Windows benchmark script](../../../tools/benchmark-win.ps1)

## Reliability checks

- C ABI v3: handle registry, refcounts, idempotent `stop()`, no events after
  stop, callback reentrancy rejection and `sgsr_start_ex` size validation.
- Replay disk buffer clone/append races, IPC fragmentation/concurrent clients
  and platform initialization races.
- Screenshots are serialized with a 5 s deadline; replay saves are queued FIFO.
- One engine per process; lifecycle calls from callbacks return
  `SGSR_ERR_INVALID_ARG`.

## Performance checks

- Bounded packet writer queue: a slow disk drops the oldest packet instead of
  stalling capture.
- Frame pacing at 60/144/240 Hz with capped catch-up and stale-frame skips.
- MMCSS priorities for capture/audio; `-verbose` prints capture, scaler, encode
  and mux timings plus queue depth and drop rates once per second.
- Use `tools/benchmark-win.ps1` (1080p60, ffprobe stats) and compare its output
  with the `-verbose` metrics.

For PageHeap, Application Verifier, ASan and TSan commands, see
[Concurrency & lifecycle testing](../../CONCURRENCY_TESTING.md).
