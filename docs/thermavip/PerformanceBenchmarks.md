# Performance benchmarks

This is a record of experiments through 2026-12-16. The reference source is `audit-remediation` at `bdca396`. Local builds changed between measurements. The rates below are observations from separate runs. Do not add the gains or use them as release thresholds.

## Application observations

The user tested Windows, WGL and a build with `VIP_WITH_VTK` enabled. The Full HD workload used MP4, YUV conversion through swscale and `VipDisplayImage`. Exact hardware, driver, codec parameters and build flags were not recorded for every run.

| Experiment | Observation | Interpretation |
|---|---|---|
| Initial Full HD playback | 50–70 FPS | Baseline before subsequent changes |
| Eight GL timing samples | Wait 8.35–9.40 ms, render 1.34–1.53 ms, swap 0.51–0.68 ms | Worker spent most of this interval waiting. Instrument the producer next. |
| GUI painter recording | About 0.10–0.13 ms | Excludes GL execution and unrelated GUI work |
| Swap diagnostics | Requested and surface interval 0, Qt actual 1, WGL 0 before and after disable, 4 samples. Separate mean swap 1.055 ms | Qt's format alone does not establish a 60 Hz throttle. |
| `MoveNextFrame()` | About 13 ms with `SWS_ACCURATE_RND` and 6 ms without | Includes decoder work. Conversion flags materially affected this workload. |
| Conditional conversion path | About 90 FPS for 1080×1920 and 1920×1080 | Both tested orientations recovered. Other dimensions need memory checks. |
| Pool uncapped, plot still limited | 117 FPS reported, plot limit 60 FPS | Corrected user figure. The rate counter could advance before GUI drawing. |
| GUI backpressure retained, plot limit 60 | Displays capped around 60 FPS | Expected coupling to GUI scheduling |
| Both limits relaxed | CPU raster 70–80 FPS, OpenGL typically 100 and up to 120 FPS | Reading could still limit throughput. |
| Condition-based event wait | Up to 20 additional FPS with OpenGL | User observation with a local variant |
| Scalar raster sharing | Roughly 10 additional FPS on IR video | Absolute rates, dimensions, type, range and histogram settings unknown |

The [player](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Gui/VipPlayer.cpp) averages recent display processing rates. That number cannot establish distinct screen presentations. Timing intervals on different threads overlap. Avoid summing them to estimate frame duration.

## Isolated engineering checks

These historical Linux measurements address specific mechanisms. No fresh Windows benchmark was run for this documentation.

| Test | Result | Scope |
|---|---|---|
| Full HD scalar copy | Approximately 0.15 ms for quint16, 0.38 ms for float and 1.33 ms for double | Copy cost only |
| Synthetic YUV420P to BGRA, 1920×1080, libswscale 8 | Two run medians of 2.086 and 2.283 ms with accurate rounding, 0.580 and 0.529 ms without | Conversion only. A sharp-edge comparison showed a maximum channel difference of 180 despite a mean near 0.45. Validate image quality. |
| Texture reuse, two streams | 2 allocations and 64 uploads for 96 blits over 32 frames | Demonstrates reuse in that test. No isolated MP4 FPS gain observed. |
| Software EGL / llvmpipe comparisons | 23 scenes, maximum channel difference 1 | Selected image comparisons only. Repeat on WGL. |
| TaskPool single-request median | Original 18.5 µs, experiment 17.7 µs | Small difference |
| 200,000 empty requests | Original 3.6 ms, experiment 14.1 ms | Significant submission cost under burst load |
| 32 idle workers over one second | Voluntary context switches fell from 2,137 to 1 | Idle win with a throughput trade-off |

## Repeatable comparison protocol

1. Save revision, working diff, release flags, Qt, FFmpeg, GPU driver, screen refresh, visible viewport pixels and display count. Record sample format, dimensions, row stride, frame count and whether the file is cached.
2. For throughput disable `UsePlaySpeed`, set `pool->setReadMaxFPS(0)` and use a high positive plot rate such as `player->viewer()->area()->setMaximumFrameRate(500)`. Zero clamps to 1 on the reviewed plot area. Read settings back after startup and restore them afterward.
3. Test the same sequence with a real decoder and with pre-generated owned frames. Compare raster and GL, varying one setting per run. For IR, vary automatic bounds and histogram equalization independently.
4. Assign a sequence ID before publication. Log it at read, terminal apply, GUI paint, GL execution and swap. Count dropped, repeated, pruned and timed-out IDs. Exclude warm-up and drain outstanding work at the end.
5. For each stage report unique IDs divided by elapsed monotonic seconds, median and 95th percentile latency, and maximum queue depth. Repeat at least three times. Report timed playback separately with skip policy and requested speed.

A faster rate with missing required GUI frames fails the maximum-speed playback goal. See [RenderingArchitecture.md](RenderingArchitecture.md) for what each checkpoint can prove.
