# Eclipse 3.0.0-interp.1 · real-pair presentation

The production entry point is RecordGenerate in gamescope/src/kfg/kfg.cpp. This branch uses KfgPairClock on every supported panel. KfgVector, the old projection estimator, the training tools and the hybrid harness are retained for comparisons only. They are outside the live frame path. The file names kfg_predict.comp and kfg_velocity.comp remain part of the build interface.

## Clock and data ownership

At display slot n, choose target j = n − d. Render a synthetic picture only when a < j < b, where both source IDs already exist in the real ring and a and b are their latch slots. The phase is (j − a)/(b − a). A real endpoint can be presented directly. Missing, invalid and stale data can produce holds. Source discontinuities, gaps longer than five ticks, UI switches, format and refresh changes restart the relevant history. There is no queue of generated anchors.

On 60 Hz the delay is two ticks. At higher refresh the clock starts with two ticks for a two-tick pair and three for longer intervals. A four-tick gap extends a short clock to three. A later three-tick interval can use the current solve on arrival if still running at two. Two five-tick gaps within twelve arrivals can extend the offset to four. A two-tick arrival or twelve arrivals without a long gap retires that extension. A quiet or cut pair after eight consecutive two-tick arrivals can recover the short delay. These are display-clock offsets. They do not measure controller latency.

Three real textures hold A, B and C. When C arrives, the target can still be between A and B. Consume the matching field before submitting B/C analysis on the same queue. Since d ≤ span + 1, the next slot cannot need that older pair. If the new pair is needed immediately, compute its full field first in the composite. Otherwise submit analysis during the existing presentation window. The CPU never waits to qualify a stick sample. A witness pass samples for copies or an early B before classifying a presentation. Actual flips, repeats and missed deadlines remain separate. The offline replay reads back synchronously and cannot exercise the display driver, GPU pressure or witness accounting.

## Pulse, detail and safety

Pulse learns in-session correlations between both stick histories and measured displacement. Trigger changes suspend timing corrections. In SDR the shift is bounded by 0.075 × 4t(1 − t) and must stay inside the pair. In the rotational path the analytic curve and Pulse compete for one phase. Their accelerations are never added. The visual curve retains control at strong braking and reversals. The single-sample time hint is capped at ±0.05 around that curve. The radial path can use an in-pair adjustment. HDR and an immediate solve without completed observations use no input shift.

For adjacent in-pair phases the gap is at least 1/5. With |bend| < 1.1 the visual curve is t − bend × t(1 − t)/2. Over the allowed phases adjacent visual times differ by at least 0.2 × (1 − 0.55 × 0.6) = 0.134. Even two opposing residuals of magnitude 0.05 preserve order. At larger bends the visual curve alone is used. Each of its braking branches retains a strictly positive contribution from an increasing quadratic when the clipped term saturates. This argument concerns phase order, not the correctness of inferred motion or the identity of visible surfaces.

Each pair has a single bidirectional selection field. SDR motion analysis uses the last real pair to validate camera support on the current two images (Oracle). Detail recovery (Resonance), sight protection and foreground checks are conditional. The camera path uses the sharp footprint throughout a turn. The shutter estimate modulates high-frequency recovery. It no longer selectively blurs entire intermediate camera views. The source endpoints are not warped or sharpened. High load can suspend additional detail processing. Unobserved detail, true disocclusion, rolling UI and abrupt speed changes can still produce errors.

## Reproduction

Use predictive/pair_build.sh for the current replay. The legacy trace_build.sh is only for the historical checkout. Run predictive/vector/run_pairs.sh with the original 21ec59e kedavra directory and a fresh output directory. An optional third argument is a private path to IMG_4073.mov. Only its 68th decoded frame is used as a texture. Timings in replay logs include software execution and readback. The paired video aligns scene instants and deliberately removes latency differences. For hardware use hardware/capture.py with the bundled test notes.
