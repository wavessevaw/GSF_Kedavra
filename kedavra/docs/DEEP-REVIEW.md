# Engine review of Audit.2
Pinned baseline 6eb7d64c9c55922fa48a5880b431530e151f4e4c.

- Native cadence counter and interval collection are independent of FG history resets.
- Ignore Steam UI and app-less surfaces and reset interval baseline on app transitions.
- Report observed refresh even if generation has never initialized.
- Retry incomplete SMAA image-pair allocation and do not retain half an allocation.
- Scope delayed SR GPU budget timestamps to the exact activation epoch, not just AppID.

No modifications to shader code, spatial reconstruction, FG scheduler rules or tuning.
Full Gamescope build and unit test required before integration. Actual display/driver behavior still needs physical Deck validation. Presentation FIFO attribution and GPU lifetime synchronization remain under review.

## DRM attribution
Pinned Gamescope DRMBackend.cpp lines 4381–4468 wait for the page flip inside Present(). Previously OnPresented appended the decision after that return, so FIFO rows could lag by one presentation. Register before drmModeAtomicCommit and cancel failed commits; match the actual DRM context and presentation number. Unmatched flips are explicitly unknown. Fixed bounded storage, no GPU wait or new shader work. Unit test covers callback before return, failed commit, context reuse, out-of-order and exhaustion. Full compositor build and hardware trace required.

## GPU timestamps and coherent display status
- Count only complete analysis pairs with matching serial numbers; a luma-only initial frame, interrupted pair or missing timing slot is not a complete analysis measurement.
- Unexpected VkResult disables the affected measurement path without destroying a potentially in-flight pool or reusing its slots. No new GPU waits. Composite timing failure uses existing SR unsupported fallback.
- Take the flip counters under one lock for the status file. Do not calculate missed periods across unknown presentations or refresh changes.
- Regression covers missing, interrupted, duplicate and single-submission analysis timing. Actual GPU timings still require hardware.

## Resource lifetime and configuration transitions
- Verified pinned upstream CVulkanCmdBuffer::bindTexture/bindTarget hold references and resetCmdBuffers retires by completed timeline sequence. No manual destruction or new GPU waits added.
- Reset source history whenever a changed specification uses pre-generation filters on either side. Focus-only changes do not reset motion history. Invalidate spatial result cache on post changes or Blade disable.
- Release unused SMAA targets when its mode is disabled; release HUD texture on explicit HUD-off and distinguish changed file path or a missing file from unchanged mtime.
- Guard command-buffer allocation failure in SubmitAnalysis, keeping the pending analysis for existing retry/inline completion.
- Test all filter placement transition classes. Full device lifetime and driver stress still require hardware; no performance gain claimed.

## Idle HUD GPU work
The writer calls utime on unchanged pixels as a keepalive. Previously every such touch triggered a full bitmap transfer. Exact byte equality now suppresses an unchanged upload while keeping unrecorded uploads and new textures. Geometry/input metadata is still refreshed. This removes one redundant upload per unchanged refresh, not a measured frame-rate improvement. Tests exercise all upload decision branches.
