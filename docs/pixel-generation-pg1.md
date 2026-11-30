# Pixel Generation PG.1 (experimental)

The 5:4 SR.8.1 + Edge AA path is retained. PG.1 evaluates an independent previous real-frame lattice sample at the projected current-frame coordinate, computes a bounded signed luma residual against a Catmull-Rom prediction from the existing stage-2 HR tile, and adds a confidence-weighted correction to stage 3. This is a point-sampling hypothesis, not a reconstruction guarantee for unknown game AA or blur.

- One previous real anchor, existing bidirectional level-2 flow, scene-cut stats, no generated images as observations.
- FG on, exact SDR 1024x640 -> 1280x800, completed analysis and identity-matched real frame only. FG-off, generated frames, missing history or unsupported geometry use spatial SR unchanged. Fixed-screen pixels, integer motion, cuts, inconsistent flow, large residuals and out-of-bounds samples reject the correction. HUD protection is heuristic, not a separate mask.
- No new global buffers or dispatches; extra texture reads, arithmetic, shared-memory reads and registers cost GPU time. Existing SR budget guard applies.
- Experimental convar kfg_sr_pixelgen defaults true on this branch. Toggle false for baseline A/B. The real-only prototype may pulse at the FG cadence; generated-frame correction is a separate research step.
- CPU analytic test uses a Catmull-Rom spatial surrogate and oracle motion. It is not a GPU quality benchmark or evidence of improved production SR. Hardware profiling, actual SR A/B and real/generated cadence consistency are required before promotion.
- Candidate plugin 4.0.2-pre.1 is an isolated CI artifact, never published as a stable release.
