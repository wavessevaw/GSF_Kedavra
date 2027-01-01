# Eclipse 3.0.0-interp.2 · Vector

Gamescope accepts real images into a three-slot ring. Only the game can write this history. A display decision can show a real frame, evaluate a phase strictly inside two adjacent real frames or hold. No scene colour is extrapolated. The live entry point is `RecordGenerate` in `gamescope/src/kfg/kfg.cpp`. Historical projection code, earlier research notes and legacy replay programs remain for comparison.

## Two clocks, one queue

For display slot n and delay d the ordinary target is j = n − d. Suppose the latch slots of consecutive real frames A and B are a and b. For a < j < b use t = (j − a)/(b − a). Missing or stale data can cause holds. Changes of game, format or refresh and source discontinuities invalidate history.

On 60 Hz the delay is two ticks. At higher refresh the clock starts with two ticks for a two-tick pair and three for longer intervals. A four-tick gap extends a short clock to three. A later three-tick interval can use the current solve on arrival if still running at two. Two five-tick gaps within twelve arrivals can extend the offset to four. A two-tick arrival or twelve arrivals without a long gap retires that extension. A quiet or cut pair after eight consecutive two-tick arrivals can recover the short delay. These are display-clock offsets. They do not measure controller latency.

Three real textures hold A, B and C. When C arrives, the target can still be between A and B. Consume the matching field before submitting B/C analysis on the same queue. Since d ≤ span + 1, the next slot cannot need that older pair. If the new pair is needed immediately, compute its full field first in the composite. Otherwise submit analysis during the existing presentation window. The CPU never waits to qualify a stick sample. A witness pass samples for copies or an early B before classifying a presentation. Actual flips, repeats and missed deadlines remain separate. The offline replay reads back synchronously and cannot exercise the display driver, GPU pressure or witness accounting.

### Continuum

The Gamescope hook forwards the base commit ID with its readiness stamp from commit_t::Signal. This stamp is a proxy for the time of the pose. It is not the game's simulation clock. At 25 FPS a 90 Hz display sees a mixture of 3- and 4-slot gaps even if the true source period is constant. Treating every latch as the pose time can make the reconstructed camera alternate between too fast and too slow.

For each completed interval let T be the refresh period, D = (readyB − readyA)/T and ageB = (targetB − readyB)/T. Keep a window of 12 ages. Define r as ageB minus the midrange of that window. Request a displacement q = max(−0.42, r) only when r < −0.085. Positive shifts could require a future pair and are omitted. For a verified turn the proposed in-pair phase is

    u = t + ((1 − t) × previous_applied + t × q) / D

The previous applied term is zero when A was actually selected directly. If j = b and q is negative, the same real A/B field may serve one last sample at 1 + q/D before it is retired. B still enters the source history unchanged. This costs up to one more warp for that pair. It adds no solve, submission or extra slot. The maximum pose offset requested is 0.42 display periods in the estimated source time, about 4.67 ms at 90 Hz. This policy does not promise a lower input delay.

The path requires SDR at 80 Hz or above, a three-slot clock, real 3/4 gaps, stable D in [3.035,3.965], nine stable intervals, an observed cadence transition with consistent visual velocity, and slack. Camera speed and speed changes are checked in units per readiness interval. Timing alone is insufficient. A cold solve can be qualified by the preceding verified turn. Actual pixels still use the current pair. Cuts, pauses, unreliable stamps, stalls, unstable motion and pressure disable corrections. See `kfg_continuum.hpp` for the precise reset, vote and hysteresis rules.

At least six completed standalone warp timings are required. The most recent 24 are retained. The bound is the maximum below 20 observations and otherwise the second largest. It must stay below 24% of T and fit in the remaining compositor window with 5% of T to spare. Other GPU work can still cause a missed deadline. The replay's controlled signal fixture assumes available margin.

### Order and controller response

Both sticks can alter timing after a measured association with camera motion. Aim and trigger activity can suspend adaptation. The ordinary interpolation clock still works with no controller. Continuum never consumes generated poses as observations.

Ordinary phases are spaced by at least 1/5. For a corrected interval the previous phase p is at most 0.75. Even if a deadline blocks one adjustment, the next phase is bounded below by p + 0.17. Corrections can only retard a sample. The first corrected phase is at least 0.17 and a corrected terminal phase is strictly below one. When the Pulse residual is active, the visual curve is f(t) = t − b t(1 − t)/2 with |b| < 1.1. On [0.17,0.75] the smallest possible f(p+0.17) − f(p) is at least 0.17 × (1 − 0.55 × 0.67) = 0.107355. Two opposing residuals of magnitude 0.05 leave a positive gap. At stronger bends only the monotone visual curve remains. The clipped stop branch always keeps a positive share of the rising quadratic. These are bounds on the camera phase inside one pair. Occlusion, discrete held frames and independent local motions can still cause discontinuities.

When clock ratios are ambiguous, a similarity between the two fitted motions cannot itself certify constant velocity before a hard stop. Store the discrepancy against the raw latch ratio for the next stop decision. After a strong measured reversal, admit a rising speed on the following interval when both lens estimates agree. This addresses false early arrivals around a 3↔4 transition.

## Visibility and camera recovery

If the robust fit and pure rotation fit both fail, a plausible large horizontal pan with distributed support can request a second search. One existing 256-lane statistics group searches displacement, divergence, pitch and focal ratio in four rounds. Each trial compares 48 probes. Independent probes validate the winner in all four quadrants against identity. This is a more expensive exceptional path. It can miss real foreground motion, particularly when several depths have different apparent scales. At high pressure or in HDR this search is disabled.

At a disputed wide-angle SDR sample, verify an apparent screen attachment on overlapping small footprints. Test each landed source against a slower surface using its locally transported correspondence and neighbouring motions. When only one side is occluded, sample the other side. Outside-frame rays have no weight. Existing reticle protection and the local layer test run first. Oracle and Resonance remain in the measured-pair pipeline.

### Trained residual

Only disputed, unmasked background rays use the learned residual. A small network estimates a weight correction using luminance difference, its magnitude, the sum and difference of two local green-channel contrast ranges and signed phase. Evaluate a shared 5 → 4 → 1 ReLU network on both orderings. Subtract the outputs and clamp the result h to ±0.9. Its contribution is

    weight_B = t + t(1−t) × smoothstep(0.055,0.16,|Y_A−Y_B|) × h

Swapping A/B and replacing t by 1−t changes the sign of h. The weights exchange and remain in [0,1] because 0.9t(1−t) ≤ min(t,1−t). A convex blend cannot invent a new colour outside the segment joining the selected filtered samples. This does not imply perfect source ownership. Twenty input coefficients, four biases and four output coefficients use 112 bytes of FP32 constants. No standalone inference dispatch, external model file or frame-sized tensor is required. Shader code size, register traffic and texture accesses still matter.

Training uses the old solver to identify disputed rays under the teacher macro. Two synthetic sweeps use a separate layout seed, colours and rates. A rasterized reference is consumed by the offline loss only. The runtime has no access to this reference. The data are from the same renderer as the controlled tests. See `continuum/fit.sh` and `continuum/train.py`.

## Diagnostics and reproduction

Protocol 12 requires `interpolation_only=true` and `predictive=false`. `kfg_continuum` controls readiness correction. `kfg_visibility` controls the local support checks, learned blend and extra travel search. Both are enabled by default. The clock ambiguity fix remains active. `continuum_slots`, `continuum_edges` and `continuum_budget_skips` count decisions, terminal adjustments and skipped opportunities. Never add them to confirmed flips. `warp_p95_us` is the rolling standalone cost bound. `coverage_enabled` reports the toggle, not per-pixel activity.

Run `bash predictive/vector/continuum/run.sh /path/to/interp.1/kedavra /path/to/new-results`. The optional third parameter is the owner's IMG_4073.mov. Only its 68th decoded frame supplies a texture. `continuum/direct.py` is a separate offline test with privileged synthetic endpoint geometry. No depth or game motion-vector hook is installed. No ANR runtime or weights are bundled. The previous `run_pairs.sh` targets a different historical checkout.

The replay is synchronous, omits display hardware and makes no measurement of input-to-photon latency, hardware Pace or device power. Use `hardware/capture.py` for counters from a real Deck.
