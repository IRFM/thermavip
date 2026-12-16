# Threading and synchronization

Use this as a lock and wait review checklist for Thermavip playback. Source references pin `audit-remediation` at `bdca396`. Local revisions and experiments are identified explicitly.

## Who can wake whom?

| Caller | What it may wait for | Progress depends on |
|---|---|---|
| Playback worker | Reader completion, pacing, selected terminal objects | Decoder progress, worker scheduling and GUI service |
| Asynchronous processing object | Pending runs or input readiness | Producer publication and scheduling strategy |
| Display worker with GUI backpressure | Completion of its own dirty-item request | GUI dispatch, paint state or a bounded fallback |
| GUI thread | Worker completion during stop or teardown | Continued event service if that worker needs the GUI |
| Native GL worker | Recorded commands | GUI recording, complete frames and a usable context |
| VTK widget | Scene data locks | Processing code releasing wrappers before GUI-dependent waits |

When diagnosing a hang, capture all thread stacks at once. A busy decoder repeatedly calling the same method suggests a progress failure. A GUI blocked on a worker that is waiting for a GUI callback suggests a cycle. These require different fixes.

## Worker scheduling

In [VipProcessingObject.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipProcessingObject.cpp), inspect `TaskPool` submission, counter consumption, idle waiting, clearing and completion together. The pending counter records work. A condition wake only prompts a waiter to recheck state.

A producer can increment and signal after the worker sees no work but before it starts waiting. The original 15 ms idle timeout gives the worker another chance to see the count. An isolated missed wake therefore usually adds latency. The timeout does not prove that concurrent clearing, shutdown and submission are safe. Do not remove it without addressing the gap.

A candidate protocol should protect the transition into sleep with the same synchronization used by the notifier, test the predicate in a loop, separate work availability from completion, and wake blocked callers during shutdown. Preserve batching where possible. The archived experiment locked each submission. This improved idle behavior and slowed bursts. See [PerformanceBenchmarks.md](PerformanceBenchmarks.md).

## Event processing

[VipCore.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipCore.cpp) is the comparison point for `vipProcessEvents(bool* keep_going, int milli)`. The proposed replacement uses a shared state per posted marker. This avoids global reads of `thread_processing` and `processing_result` racing other callers.

1. Prepare state that outlives a caller timing out. Post the event to the GUI-affine receiver.
2. On the worker, lock the state mutex. While the marker is pending, check cancellation and remaining time, then wait. A condition wait releases the mutex and reacquires it before returning.
3. In the marker destructor, take that mutex, change the predicate and signal the waiter. Recheck the predicate after every wake. The marker may already be gone when the worker first locks.
4. On the GUI thread, guard recursion and service events within the remaining budget. Never block waiting for the GUI to deliver its own marker.

| Result in the proposed version | Meaning |
|---|---|
| 0 | Marker completed |
| −1 | Cancellation or no application |
| −2 | Deadline reached |
| −3 | Recursive GUI call |

Nonpositive `milli` means no deadline in that proposal. Compare local variants for zero. Short bounded waits allow cancellation checks when the flag has no wake mechanism. The retained `bool*` interface requires a valid lifetime and synchronized access. Polling a concurrently written plain boolean does not make it safe. Marker destruction can also occur during event removal. Never treat it as proof of painting.

## Lock boundaries

- In the seek-aware [pool](ProcessingArchitecture.md), use `readMutex` to protect the position snapshot and the final check before committing a read. Release it before pacing, sink waits or GUI event processing.
- In the display revision, give each request its own completion state. Reject stale callbacks after cancellation or target destruction. Keep event delivery possible during shutdown.
- In [VTK](VipVTK.md), lock shared inputs together and release the guards before publishing the result. Avoid blocking GUI calls while holding a scene lock.
- Keep the lifetime of queued images independent of temporary locks. Ownership protects storage after the producer returns.

## Tests before changing the protocol

Exercise submission at the sleep boundary, bursts, clear during work, worker exit, simultaneous waits, recursive GUI entry, timeout followed by late delivery, destroyed receivers and stop during painting. Count submitted, executed, intentionally discarded and pending work separately. Compare idle context switches, wake latency percentiles and burst throughput. A successful throughput test cannot exclude a rare deadlock.
