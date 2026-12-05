# Engine review of Audit.2
Pinned baseline 6eb7d64c9c55922fa48a5880b431530e151f4e4c.

- Native cadence counter and interval collection are independent of FG history resets.
- Ignore Steam UI and app-less surfaces and reset interval baseline on app transitions.
- Report observed refresh even if generation has never initialized.
- Retry incomplete SMAA image-pair allocation and do not retain half an allocation.
- Scope delayed SR GPU budget timestamps to the exact activation epoch, not just AppID.

No modifications to shader code, spatial reconstruction, FG scheduler rules or tuning.
Full Gamescope build and unit test required before integration. Actual display/driver behavior still needs physical Deck validation. Presentation FIFO attribution and GPU lifetime synchronization remain under review.
