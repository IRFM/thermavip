# Rendering architecture

The interactive 2D path has three useful checkpoints. A display accepts data, the GUI paints a plot, and an optional OpenGL worker executes recorded commands. Measure each separately. Source links refer to `audit-remediation` at `bdca396`.

## From a display input to a plot

[VipDisplayObject.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/VipDisplayObject.cpp) contains `VipDisplayObject::apply()`, the item notifier and `VipDisplayImage`. A batch can end with only its last image assigned to the spectrogram. Even if the input is FIFO, several samples can become one visual update. Check component extraction and item formatting when the data path looks inexpensive.

The baseline notifier could release a worker when its dirty item was collected. The delivered display revision retains per-area batching and assigns separate completion tokens. During visible maximum-speed playback, or timed playback without skipping, a queued GUI check observes `displayInProgress` after the item update. A 1 ms retry and a 1500 ms safety deadline bound the wait. Hidden, minimized, destroyed and streaming targets require separate handling. A direct GUI caller must never block on its own event loop.

Follow `updateScheduled` in [VipPlotItem.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/VipPlotItem.cpp) and `markNeedUpdate`, `updateInternal` and `paintEvent` in [VipPlotWidget2D.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/VipPlotWidget2D.cpp). The pending flag clears at paint entry. This gives practical backpressure at the GUI boundary. It cannot certify paint completion, buffer swap or scanout. Log deadline releases separately.

## Raster ownership

| Input | Work to trace | Lifetime rule |
|---|---|---|
| RGB video | Decoder BGRA output, optional conversion, image wrapping and painter upload | Retain backing memory for as long as a queued command may read it. |
| Owned dense scalar array | Range selection, resampling, histogram, mapping to display colors | Share the handle in the scalar revision. Respect copy on write. |
| Borrowed or strided scalar view | Materialize an owned dense representation | Apply this on the first frame too. Preserve origin and orientation. |
| Shared raster with cached image | Per-display precomputation and image reuse | Isolate mutable metadata. Two displays can use different ranges. |

The baseline [VipPlotRasterData.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/VipPlotRasterData.cpp) includes an optimization that copies into a previous array. The scalar revision removes that copy for eligible inputs. A raw pointer saved before sharing can bypass detachment. [VipNDArrayBuilder.h](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/DataType/VipNDArrayBuilder.h) can recycle storage once the final owner releases it.

For IR, trace [VipPlotSpectrogram.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/VipPlotSpectrogram.cpp), [VipAxisColorMap.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/VipAxisColorMap.cpp) and [VipColorMap.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/VipColorMap.cpp). Inspect `computeImage` and `computeHistogram`. Check array hash, interval, histogram state and equalization strength before assuming reuse. Inspect smoothing and `SameBinHeight` in histogram extraction. A shader applying a lookup table still needs the distribution for the frame. Compare the sampled domains of range and histogram calculations before combining them.

## Native OpenGL path

[QThreadOpenGLWidget.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/QThreadOpenGLWidget.cpp) records painter operations on the GUI thread. The rendering thread executes them against a native window. Follow separators and `popFrontUntilSeparator` to see whether older queued frames can be removed. With zero `maximumPaintTime` the GUI can return immediately after recording. Some error paths advance `completedFrameId`. A strict renderer acknowledgement would need to distinguish execution, pruning and failure.

The pinned source already contains persistent texture handling. Inspect `blit()`, cache eligibility, reuse, eviction and painter fallback. A cache hit can save allocation while retaining the full upload cost. Count allocations, uploads and bytes. Check clipping, transforms, opacity, source rectangles, composition and device pixel ratio against a raster reference. Batch only compatible adjacent operations and retain draw order.

## Choosing the next probe

- If input IDs advance faster than paints, inspect batching, visibility, plot timer and wait completion.
- If GUI IDs advance faster than GL execution, count pruned frames and inspect command queue depth.
- If GL mostly waits, time decode, conversion and display scheduling before optimizing uploads.
- For native VTK rendering, follow [VipVTK.md](VipVTK.md). It uses a separate widget and context contract.

See [PerformanceBenchmarks.md](PerformanceBenchmarks.md) for measured rates and controls.
