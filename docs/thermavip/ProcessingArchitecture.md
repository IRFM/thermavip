# Processing architecture

Use this chapter to trace one temporal sample from a reader to its consumers. Source links pin `audit-remediation` at `bdca396`. The playback corrections described below were developed separately. Check the local diff before diagnosing behavior.

## Follow one sample

```mermaid
flowchart TD
    P[Pool selects a time] --> R[Temporal readers]
    R --> O[VipOutput publishes VipAnyData]
    O --> I[Filter input buffer]
    O --> B[Another consumer]
    I --> U{Execution mode}
    U -->|Asynchronous| T[TaskPool]
    U -->|Synchronous| S[Caller requests update]
    T --> A[Filter apply]
    S --> A
    A --> D[Display input]
    D --> G[GUI update and paint]
    B --> W[Playback waits for selected sinks]
    D --> W
```

The arrows show dependencies. A display task can finish before a GUI paint. The display wait revision changes when the task may return. See [RenderingArchitecture.md](RenderingArchitecture.md).

1. [VipIODevice.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipIODevice.cpp) contains both the device clock and pool playback. Pool time is in nanoseconds. A reader can resolve the requested time to the nearest available sample. Record both times when tracking duplicates.
2. `VipProcessingPool::readData()` coordinates device access under `device_mutex`, runs pre-read callbacks and requests `read(time, true)` on eligible open, enabled temporal devices. A build with OpenMP can parallelize multiple reads. This does not imply consecutive frames of one decoder can run concurrently.
3. [VipProcessingObject.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipProcessingObject.cpp) implements the ports. `VipOutput::setData()` caches the datum under a spinlock and forwards a local value through the connection or custom sender. Follow output time handling and optional buffering here. `VipAnyData` carries payload, time and attributes. A copied envelope may still share its pixel storage.
4. `VipInput::setData()` pushes into the configured buffer. The asynchronous path considers whether buffer size changed before requesting another update. A replacement in a full buffer can change the payload without increasing pending work.
5. Follow `update()`, `runNoLock()` and the subclass `apply()`. A filter consumes input and publishes output. A terminal display can enqueue GUI work without another processing output.

## Scheduling and retention are independent

| Setting or operation | Consequence for diagnosis |
|---|---|
| FIFO | Preserves order among retained samples. Check capacity, overflow and how many entries each apply consumes. |
| LIFO | Newest retained sample is consumed first. Older entries can wait. |
| LastAvailable | Replacing a pending sample is intentional. Suitable for a live preview that values freshness. |
| OneInput / AllInputs | Controls readiness. OneInput has value zero. AllInputs alone does not align source timestamps. |
| AcceptEmptyInput / SkipIfBusy / SkipIfNoInput | Inspect the readiness and rejection paths before attributing missing output to the renderer. |
| Synchronous / NoThread | A synchronous update can request source updates recursively. Inspect whether the caller executes the work directly. |
| wait(false) / wait(true) | Wait for the target alone or include its sources. Inspect the reverse traversal of `allSources()` before assuming a global dependency order. |

See the [strategy declarations](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipProcessingObject.h) and [worker protocol](ThreadingAndSynchronization.md). On a branching graph, two leaf waits may traverse the same upstream subgraph. Count traversals and time them before caching a graph order. Any cache must survive disconnection, deletion and topology edits.

## Playback policy

**Maximum speed.** The application goal is one GUI draw per temporal frame. Select the next sample in the requested direction, read it, let terminal work finish and run frame callbacks. Only then decide whether to stop or wrap. Keep playing state active through the last wait. On repeat, schedule the starting sample in its own iteration. Reasserting the run flag in the worker can undo a stop requested just after `play()`.

**Timed mode.** With `UsePlaySpeed`, derive the target from an origin and elapsed monotonic time. The seek-aware revision records the last expected pool time. An external position, speed, direction or mode change starts a fresh clock. Update the expected position even while waiting for the next target. A slider can call `read(t)` directly, so handling only `seek()` misses a path. See [VipPlayWidget.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Gui/VipPlayWidget.cpp).

**Limits.** `readMaxFPS` and the plot-area rate are independent. Compare the effective values after startup. The user removed the unconditional `vipProcessEvents()` from `runPlay()` locally. Preserve this when comparing revisions.

## Regression checklist

Use a tiny sequence with visible frame numbers. Record requested time, resolved sample ID, sink ID and GUI paint ID. Exercise forward and reverse, repeat, one frame, failure, immediate stop, seek during a wait and restart from a chosen time. At 10× speed play MP4 to EOF and call `first()`. If the read never returns, inspect the decoder before changing pool scheduling. See [KnownIssues.md](KnownIssues.md).
