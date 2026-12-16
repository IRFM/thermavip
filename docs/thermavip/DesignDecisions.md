# Design decisions

These records capture the playback and rendering work through 2026-12-16. They distinguish user preferences, local fixes and experiments. Compare the working tree with [the pinned source](https://github.com/IRFM/thermavip/tree/bdca39620bde02638aae9ba7067a98d1898ffe8b) before applying them to a new branch.

## D01 · Preserve temporal frames through GUI drawing

**Accepted goal.** Maximum-speed playback should advance as quickly as the GUI can draw every sample. Accept the performance cost of waiting for visible terminal displays. Use FIFO for temporal data, inspect batch consumption and allow live previews to coalesce when freshness matters.

The earlier 117 FPS processing result with a 60 FPS plot limit showed why counting processing callbacks is insufficient. The local notifier revision delays worker release through the GUI update. It has exceptions for visibility, cancellation and timeouts. If recording or scientific validation needs every rendered frame, define the required checkpoint and test sequence IDs there.

## D02 · Retain the native threaded OpenGL widget

**Preferred implementation.** Keep GUI painter recording and native-window GL execution. A `QOpenGLWidget` presenter experiment encountered a WGL context freeze, followed by sizing, flicker and throughput problems. The native design performed better on the user's video workload.

Asynchronous execution permits queue pruning. A future requirement for guaranteed rendering needs bounded queues, explicit failure and cancellation outcomes, and backpressure through successful execution. Keep this separate from D01.

## D03 · Keep VTK on its existing context path

**Conservative default.** `VipVTKWidget` uses `QOpenGLWidget`, a VTK render window and an interactor. A change to its base class would affect context ownership, event routing, picking, overlays and capture. Revisit only with a measured VTK-specific bottleneck and a prototype that preserves the [VTK integration checks](guides/VipVTK.md).

## D04 · Keep playback policy separate from rate settings

**Local choice.** Preserve `readMaxFPS` and the plot-area limit when replacing `runPlay()`. A prior rate regression came from overwriting a local setting. Keep the final sink wait before stop or repeat. Rebase the timed clock on external seeks. Do not silently restore the unconditional per-frame `vipProcessEvents()` removed by the user.

Retain event servicing where a GUI wait needs worker callbacks. A posted event is an event-loop checkpoint. Painting has its own completion conditions.

## D05 · Retain the cancellation signature and defer TaskPool replacement

**Compatibility choice.** Keep `bool* keep_going` for now. Use per-caller state and predicate-based waits in the proposed event helper. Unsynchronized flag writes remain an open concern.

**Experiment deferred.** The alternative scheduler substantially reduced idle wakeups and increased empty-burst submission time. Reconsider after measuring a representative processing graph, including idle power, tail latency, shutdown and cancellation. See [ThreadingAndSynchronization.md](ThreadingAndSynchronization.md).

## D06 · Share owned dense scalar frames

**Locally successful.** Remove redundant scalar copies while retaining ownership, origin, copy-on-write behavior and per-display precomputed image metadata. Materialize borrowed or strided views. Buffer recycling requires the last queued consumer to release its reference. The user gained roughly 10 FPS on IR video. Measure remaining range and histogram passes before moving work to shaders.

## D07 · Evaluate GPU optimizations against the actual workload

**Measured trade-off.** Pixmap batching and persistent textures produced no clear application FPS gain in the MP4 test. The pinned source already has a texture cache. Count allocations, uploads, state changes and worker idle time before changing it. The pixmap batch limit of 256 was an implementation choice. Revisit it with representative symbol counts and draw-state changes.

## D08 · Treat conversion flags as an empirical workaround

**Provisional.** Conditional accurate rounding recovered throughput on both tested Full HD orientations. Preserve memory checks and image comparisons when changing FFmpeg versions, dimensions or destination storage. Diagnose the original corruption independently of the flag.

## Maintaining these records

When a decision changes, record the date, revision, workload, measured consequence and which decision it supersedes. Keep raw observations in [PerformanceBenchmarks.md](PerformanceBenchmarks.md) and active risks in [KnownIssues.md](KnownIssues.md).
