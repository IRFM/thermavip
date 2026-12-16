# Known issues and regression checks

Status as of 2026-12-16. Source findings refer to `audit-remediation` at `bdca396`. “Confirmed locally” means the user reported success in their application. It says nothing about whether the change is upstream. Check the current diff before reopening an issue.

## Playback and decoder

### MP4 rewind hangs after 10× playback • Correction confirmed locally

Reproduce with `VipMPEGLoader`, timed playback at 10×, natural EOF and `VipProcessingPool::first()`. Inspect the active `VideoDecoder::GetFrameByNumber` in [VipMPEGLoader.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipMPEGLoader.cpp). Beware the older commented-out decoder.

At EOF a failed decode can leave `m_frame_pos == -1`. Frame zero appears to be one forward step away. Repeated failed `MoveNextFrame(false)` calls can leave the position unchanged forever. The correction requires a valid starting position for a short forward skip, checks every advance, performs a real seek from an invalid position and rejects failed seeks or empty output.

Two isolated H.264 cases recovered frame zero byte-for-byte after the correction. Retest repeated EOF, truncated files, reverse playback and a seek far from a keyframe. The patch does not comprehensively change packet draining or timestamp logic.

### Last frame and timed seek • Verify local integration

In [VipIODevice.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipIODevice.cpp), clearing the run flag early can bypass the final sink wait. Repeat can overwrite the last sample with the next cycle's first. Check a three-frame file for the exact sequence 0, 1, 2, 0 in repeat mode. Stop during the final wait and test the reverse order too.

For `UsePlaySpeed`, an old elapsed-time origin can overwrite a user seek. Try a direct timeline read and an edited-time seek while the next frame is pending. Verify playback continues from the selected position. The bundled timed-seek diff is a reconstruction. Check local FPS settings and preserve the removal of the unconditional event call.

### swscale heap corruption • Original cause unresolved

The original failing dimensions are unknown. The reviewed workaround selects `SWS_ACCURATE_RND` for widths not divisible by eight or odd heights. This flag changes rounding and conversion paths. It provides no destination padding guarantee. Check allocated bytes, plane strides, pixel format and lifetime with the actual Windows FFmpeg build. Exercise widths around multiples of eight and both height parities with guard regions. Compare pixels as well as bounds.

## Processing and display

| Status | Symptom and likely location | Verification |
|---|---|---|
| Local improvement | Processing counter exceeds GUI draws. Baseline dirty notifier can release early. | Count IDs at display, paint and GL. Include minimized, destroyed and slow targets. Track fallback deadlines. |
| Open review | `formatItemIfNecessary` in [VipDisplayObject.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Plotting/VipDisplayObject.cpp) appears to omit updating `last_format` after immediate formatting. | Count formatting calls under sustained input. Verify the last metadata change is displayed and large frames are released. |
| Known trade-off | `TaskPool` can miss a notification between checking work and waiting. | Trace wake latency near 15 ms. Test concurrent clear and stop separately before replacing the timeout. |
| Interface risk | Plain `bool* keep_going` can race a concurrent unsynchronized writer. | Audit flag lifetime and synchronization at every caller. Preserve the requested signature until an API change is agreed. |
| Deferred guarantee | Native GL can prune frames. Completion IDs may advance on failure. | Count successful executions separately from queue removal. Require explicit outcomes if strict presentation becomes a goal. |

## VTK findings from source inspection

**Multi-input processing.** [VipVTKObjectProcessing.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipVTKObjectProcessing.cpp) loops over `i` but repeatedly consumes `inputAt(0)`. With two connected inputs this may duplicate a datum or consume successive values from the first port. Time and attributes can also be wrong. The [VTK chapter](VipVTK.md) gives a regression test. No runtime reproduction or code change was made here.

**Partial PVD reads.** In [VipVTKDevices.cpp](https://github.com/IRFM/thermavip/blob/bdca39620bde02638aae9ba7067a98d1898ffe8b/src/Core/VipVTKDevices.cpp), inspect `VipPVDFileReader::readData()` when a referenced file fails. A successful outer return can coexist with a missing output update. Remove one part from a two-part timestep and compare each output's timestamp and error state. Decide whether partial data should be allowed before changing behavior.

## Performance leads

Profile repeated `allSources()` walks on a fan-out graph and memory-limited FIFO/LIFO scans under the spinlock. Measure bounds, equalization and mapping separately for IR. These are investigation candidates with no established end-to-end benefit. Use [PerformanceBenchmarks.md](PerformanceBenchmarks.md) to record results.
