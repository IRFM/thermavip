# Current checkpoint

## 2026-12-16 • Engineering reference

Seven topic chapters are indexed in [README.md](../../README.md). The reference source is audit-remediation at bdca396. No source changes were made. Preserve the local choices below. The VTK review identified a possible repeated read of port zero in VipVTKObjectProcessing::apply(). See [guides/VipVTK.md](VipVTK.md) for a two-input test. No VTK runtime test was performed. For playback work, start with [KnownIssues.md](KnownIssues.md) and check the active diff.

## 2026-12-15 • Playback and display

- The user confirmed the MP4 rewind fix works. No outstanding freeze was reported. The previous performance regression came from overwriting a local FPS setting.
- The last reviewed remote revision was bdca39620bde02638aae9ba7067a98d1898ffe8b on audit-remediation. Local changes were tested separately. The user's complete local tree and commit status are unknown.
- The user removed the unconditional vipProcessEvents call from runPlay. Keep that local choice when comparing historical files. The original bool* cancellation interface was explicitly requested. There was no decision to adopt the alternative TaskPool.
- No pending code request. If performance work resumes, first confirm the workload and which rate is being measured. The next suggested IR investigation is to measure automatic range computation, histogram equalization and color mapping separately.
- Unknowns include IR pixel type, resolution, absolute before/after rates, histogram and autoscale settings, and the original swscale corruption dimensions.
- The one-file handoff gives the technical context. See history/README.md before using a diff.

## Update format

Replace the checkpoint when the next task finishes. Keep any unresolved issues and record the date, branch and SHA, local changes, confirmed outcome, tests and platform, remaining risks, and next step. For long work, include the last command or test and the smallest useful set of files to reopen.
