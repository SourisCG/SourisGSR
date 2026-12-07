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

- Bounded capture→encoder frame queue (depth 8) with a dedicated encoder
  thread: capture never blocks on send/receive, replay append or disk I/O.
  Overflow drops the oldest frame; CFR fills the gap with duplicates.
- Bounded packet writer queue: a slow disk drops the oldest packet instead of
  stalling the encoder thread.
- CFR timeline at 60/144/240 Hz with no catch-up cap: every missed PTS slot is
  duplicated, `frames_to_skip` is always 0. VFR/content do not duplicate.
- MMCSS priorities for capture/audio; `-verbose` prints capture, scaler, encode
  and mux timings plus duplicate, encoder queue depth/drops, max catch-up,
  timeline skips, writer drops and writer queue depth once per second.
- Tests: `test-frame-queue` covers the bounded capture→encoder queue, stall
  drops and CFR timeline; `test-recorder-timing` covers 60/144/240 Hz,
  behind/paused/content and the no-skip CFR path; `test-perf-metrics` covers
  the new counters. `tools/test-cfr-pipeline.ps1` exercises the real Windows
  pipeline end-to-end.
- Use `tools/benchmark-win.ps1` (1080p60, ffprobe stats) and compare its output
  with the `-verbose` metrics.

For PageHeap, Application Verifier, ASan and TSan commands, see
[Concurrency & lifecycle testing](../../CONCURRENCY_TESTING.md).
