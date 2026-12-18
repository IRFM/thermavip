# Thermavip engineering handoff

## Start here • 2026-12-15

Thermavip is a C++/Qt application and SDK for scientific data processing, plotting, IR video, plugins and analysis. The work in this thread concerned playback correctness and throughput. The user develops on Windows with WGL and VIP_WITH_VTK enabled. Most isolated checks ran on Linux with Qt 5.15.15, Qt 6.8.2 and FFmpeg 7.1.6.

**Source of truth.** Inspect the current working tree and the requested branch before editing. The last remote snapshot examined was [IRFM/thermavip, audit-remediation, bdca396](https://github.com/IRFM/thermavip/tree/bdca39620bde02638aae9ba7067a98d1898ffe8b). A separate older scratch checkout at 81363ac had experimental widget edits. Never assume a downloaded replacement represents the user's current tree. Prefer minimal diffs and preserve local settings. The user appreciates downloadable C++ files and ZIP fallbacks.

**Working decisions.** Keep the native QWindow-based QThreadOpenGLWidget, asynchronous GL execution and GUI drawing backpressure. In maximum-speed temporal playback the user wants every frame processed and drawn by the GUI. Strict GPU presentation was explicitly deferred. Preserve FIFO for temporal playback. Live streaming can tolerate coalescing. Keep the bool* keep_going interface for now.

**Local state matters.** The user removed the unconditional vipProcessEvents call from runPlay and adjusts readMaxFPS locally. Both details can be lost when replacing files. They reported the display changes worked, about +10 FPS on IR after scalar sharing, and successful MP4 rewind after the EOF fix. The alternative TaskPool is experimental. Do not silently adopt it. No pending defect was reported after the rewind fix.

**How to resume.** Check git status, HEAD, branch and relevant diffs. Read only the section below for today's task, then verify the named functions in source. Distinguish application observations from isolated tests. For example, a playback problem usually needs VipIODevice.cpp and the relevant reader before any renderer work. In the full bundle, SESSION.md holds the current checkpoint, guides/ contains background, and history/ contains historical patches. The Markdown file is usable independently.

## Topic guide

| Chapter | When to open it |
|---|---|
| [ProcessingArchitecture.md](ProcessingArchitecture.md) | Follow samples, ports, buffers, scheduling and playback clocks |
| [RenderingArchitecture.md](RenderingArchitecture.md) | Trace GUI backpressure, raster ownership and native GL |
| [ThreadingAndSynchronization.md](ThreadingAndSynchronization.md) | Inspect wait predicates, cancellation, lock boundaries and shutdown |
| [PerformanceBenchmarks.md](PerformanceBenchmarks.md) | Compare measured rates and repeat experiments |
| [KnownIssues.md](KnownIssues.md) | Reproduce regressions and distinguish local fixes from open risks |
| [DesignDecisions.md](DesignDecisions.md) | Recover trade-offs and conditions for revisiting them |
| [guides/VipVTK.md](VipVTK.md) | Trace VTK data, filters, actors, context and interaction |

## Source map

| Area | Start with | What to follow |
|---|---|---|
| Time and playback | src/Core/VipIODevice.cpp | VipProcessingPool::play, runPlay, stop, first, seek, readData and VipIODevice::read |
| Processing | src/Core/VipProcessingObject.cpp | VipInput::setData, update, TaskPool, runNoLock, wait, allSources and buffers |
| GUI event service | src/Core/VipCore.cpp | vipProcessEvents and object() |
| MP4 and other video | src/Core/VipMPEGLoader.cpp | Active VideoDecoder implementation, GetFrameByNumber, SeekFrame, MoveNextFrame, ToArrayValue, readData. Ignore the large commented-out legacy decoder. |
| Array ownership | src/DataType/VipNDArray.h, VipArrayBase.h, VipNDArrayBuilder.h | Copy on write, views, strides, custom deleters and buffer recycling |
| Display workers | src/Plotting/VipDisplayObject.cpp | VipDisplayImage, VipDisplayObject::apply, display, ItemDirtyNotifier |
| GUI paint | src/Plotting/VipPlotItem.cpp, VipPlotWidget2D.cpp | updateScheduled, markNeedUpdate, updateInternal, paintEvent and plot-area timers |
| Raster and color | src/Plotting/VipPlotRasterData.cpp, VipPlotSpectrogram.cpp, VipColorMap.cpp, VipAxisColorMap.cpp | ArrayConverter, bounds, computeImage, histogram equalization, contour lines and cached images |
| Native OpenGL | src/Plotting/QThreadOpenGLWidget.cpp | command queue, image cache, blit, separators, pruning, completedFrameId and swapBuffers |
| UI counters and seeks | src/Gui/VipPlayer.cpp, VipPlayWidget.cpp | Rate label, timeline read(t) and edited time seek(t) |

For broader SDK questions the bundle includes VipCore.md, VipDataType.md, VipPlotting.md, VipGui.md, VipLogging.md and ThermavipPython.md. Many references point to 81363ac. Consult current headers for exact APIs. For packaging and build details start with the repository's docs, src and CMake configuration. VTK rendering has different context and thread requirements. A widget inheritance swap alone was never validated.

## How to interpret a playback result

1. A temporal reader decodes or supplies the next sample. VipOutput forwards data to inputs and asynchronous processing objects schedule work.
2. VipDisplayImage prepares the latest array in a batch and updates a VipPlotSpectrogram. Optional component extraction can add work. A FIFO alone does not ensure every image in a batch is drawn.
3. The plot area coalesces updates. Its historical default is 60 FPS with a 17 ms timer. The processing pool historically defaults to 100 FPS and a 10 ms minimum interval in maximum-speed mode. They are separate settings.
4. The player Rate label averages recent display processingRate() samples. Count distinct source timestamps or frame IDs at decode, GUI draw and GL submission to identify losses. The displayed signal, paint calls and swaps can each differ from the count of distinct screen presentations.
5. For a throughput benchmark, set pool->setReadMaxFPS(0) and raise player->viewer()->area()->setMaximumFrameRate(500) if appropriate. Zero on the plot area clamps to 1 in the reviewed implementation. Restore normal limits after the test. Log actual settings and UsePlaySpeed first.

### Observations from the user's Windows application

| Conditions | Observation |
|---|---|
| Early Full HD MP4 tests | 50–70 FPS. Average worker wait about 8.87 ms, rendering 1.40 ms, swap 0.58 ms. GUI command recording about 0.12 ms. These overlap and were recorded before later changes. |
| VTK-enabled WGL build | Qt reported swap interval 1, WGL reported 0 before and after the disable call, surface 0, samples 4. A separate average swap was about 1.06 ms. |
| SWScale | MoveNextFrame took about 13 ms with SWS_ACCURATE_RND and 6 ms without. Portrait and landscape Full HD both reached about 90 FPS after changing the flag selection. |
| Before GUI backpressure | Removing the pool limit gave 117 FPS on the processing counter while plot updates were still capped at 60. The user corrected the earlier 177 figure. |
| After GUI backpressure, limits raised | Raster approximately 70–80 FPS. OpenGL typically 100 FPS, up to 120. |
| Event synchronization | User observed up to 20 extra FPS with OpenGL after switching the event wait to a condition variable. |
| Scalar IR change | User observed roughly 10 additional FPS. Resolution, type, absolute rate, equalization and auto-range settings were not established. |

Do not add the FPS gains together. The experiments used different settings and workloads. An isolated benchmark of OpenGL should use pre-generated frames to separate decoding from drawing. For slow playback measure read, terminal waits, GUI events, intentional sleep and callbacks individually, using a monotonic timer.

## Playback correctness

**Final frame and repeat.** The original maximum-speed runPlay could read the first frame of the next cycle before the last finished. Without repeat, clearing run too early bypassed the final wait. Keep isPlaying true while terminal displays finish. For each successful read, complete sink waits and frame callbacks before wrapping or stopping. Repeat should read the new starting frame in its own iteration. Cover both directions, cancellation, read failure and the single-frame case. The play method sets run before starting the worker. Reasserting it at entry can undo an early stop.

**Timed seeking.** Pool timestamps are nanoseconds. Use a monotonic clock and an origin. Track the expected timestamp of the last successful playback read. An external read or seek, speed change, direction change or mode change resets the origin and clock. Record the new expected time immediately, including while waiting for the next frame to become due. The timeline can call read directly. Seek and seekPos also go through read. The supplied revision uses the existing recursive readMutex for a position snapshot and a final comparison before read. Release it before sleeping, waiting for sinks or processing GUI events. Test both directions, skipping enabled and disabled, seeks during target selection, restart from a chosen time and 10× EOF.

**Events.** The earlier vipProcessEvents polled a shared state with msleep(1). The replacement gives each caller a posted marker with shared lifetime, a mutex and a predicate-based condition wait. The GUI path processes events and guards recursion. Return codes are 0 for completion, -1 for cancellation or no application, -2 for timeout and -3 for recursion. Nonpositive milli preserves the original no-deadline behavior. Short timed waits allow plain cancellation flags to be rechecked. A plain bool concurrently read and written without synchronization is still a C++ data race. The user deferred an interface change. An event marker cannot guarantee paint completion. The user removed the unconditional per-frame call in runPlay. Retain event handling where the GUI itself is waiting on a worker that needs it. Validate shutdown, hidden players and independent queued GUI consumers.

## Display and rendering

**GUI synchronization.** The original dirty notifier released workers when items were collected, before displayData and painting. The delivered revision keeps per-area batching and individual completion tokens. A queued GUI check observes displayInProgress after posted raster updates and retries with a 1 ms timer. A 1500 ms safety deadline bounds stalls. It targets visible plot items during playback when maximum speed is used or timed skipping is disabled. Hidden, minimized, destroyed and streaming cases need separate handling. The direct GUI path never waits for itself. The pending flag clears at paint entry. This is practical backpressure with exceptions, not a per-frame GPU guarantee. Test multiple displays, stale callbacks, destruction and timeout.

**OpenGL.** The earlier QOpenGLWidget presenter experiment showed freezes, an incorrectly sized image, flickering and poor throughput. The chosen design records painter operations on the GUI thread and executes them on a native window in the render thread. Pixmap batching and persistent textures were exercised without an isolated FPS gain for the MP4 workload. The bdca396 snapshot already includes the texture cache. Inspect eligibility and fallbacks before adding another cache. The render queue can prune older complete frames in popFrontUntilSeparator. A zero maximumPaintTime lets GUI recording return immediately. Completion IDs may advance on error paths. A future requirement to guarantee rendering would need explicit successful acknowledgements and pruning control.

## Frame ownership and decoding

**Scalar IR.** The old same-size path copied pixels into a previous array with memcpy or convert. Share the incoming owned dense handle. Materialize borrowed or strided views even on the first frame. Preserve the raster origin and isolate precomputed image metadata when multiple displays receive the same raster. Retain copy-on-write semantics. Do not mutate a shared buffer through a cached raw pointer. VipNDArrayBuilder recycles storage after the last owner releases it. The color map and histogram computations still run. The old precomputed QImage cannot safely be overwritten while a queued draw retains it. Isolated Full HD copy costs on Linux were about 0.15 ms for quint16, 0.38 ms for float and 1.33 ms for double. These exclude rendering.

**RGB and SWScale.** The active loader writes AV_PIX_FMT_BGRA to four-byte VipRGB storage. The tested branch enables SWS_ACCURATE_RND when width is not divisible by eight or height is odd. This is an empirical workaround after earlier heap corruption. Accurate rounding changes the conversion path and can change pixel values. It provides no contractual padding guarantee. Validate unfamiliar sizes, strides and the actual Windows FFmpeg build with memory checks. Keep RGB image ownership alive across queued draws. Avoid an intermediate QImage copy unless the input lifetime requires it.

**MP4 rewind.** Failed decoding can leave m_frame_pos at -1. The old short forward skip then treated frame zero as one step away and retried MoveNextFrame(false) forever at EOF. Require a valid position for the small forward skip, check each advance, perform a real seek from an invalid position, check seek success and avoid publishing an empty image. The original decoder hung in two isolated H.264 tests. The corrected decoder recovered the first frame byte-for-byte, and the user confirmed the application fix. This did not overhaul FFmpeg packet filtering, draining or timestamp handling.

## Deferred work and decisions

- **TaskPool** keeps one worker per asynchronous object. The original 15 ms idle wait masks a missed wake between checking the count and sleeping. Pending work remains counted. A missed notification can add latency. Do not replace the timeout with an indefinite wait without changing the protocol. The experimental patch uses separate work and completion conditions and locks each submission. In one Linux test with 32 idle workers voluntary context switches fell from 2,137 to 1 in a second. A 200,000-request empty burst slowed from about 3.6 to 14.1 ms. The user did not adopt this replacement. Explore preserving batch consumption and atomic submission if warranted.
- **Formatting** deserves review. At the inspected revision formatItemIfNecessary did not update last_format after immediate formatting. The timer may never throttle metadata processing. A fix should preserve the last metadata update and release retained images.
- **Graph traversal** may repeat allSources for every leaf wait. Profile fan-out before caching a dependency order. Invalidate on topology changes and account for lifetime and cycles.
- **FIFO/LIFO** memory-limited pushes scan retained entries under a spinlock. Consider incremental byte accounting with tests for every removal and reset path.
- **IR follow-up** should measure bounds, resize, histogram, equalization, mapping and allocation independently. Check whether range and histogram use the same domain and sampling before combining passes. Compare NaN, infinity, constant frames, cropped data and interval boundaries. SIMD, lookup tables and QImage recycling remain hypotheses.
- **Multiple frames in flight** requires bounded queues, ordered delivery, cancellation, seeks, stateful processing and recording semantics. No such redesign was adopted.

## Validation boundaries

Linux compilation and focused test harnesses covered selected Qt 5/6 playback, display, scheduler and data paths. Isolated tests do not establish end-to-end Windows presentation behavior. Some GCC builds required -fpermissive for an existing return statement in VipNDArray.h. Qt 5 full MPEG source checks also encountered a pre-existing metatype error. The Qt 6 loader compiled. Recheck all assumptions against the user's active revision and build flags.
