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
