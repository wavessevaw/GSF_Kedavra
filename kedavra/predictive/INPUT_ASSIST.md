# GFG Eclipse 1.0.0 · Kedavra Pulse

Pulse is the automatic camera timing path for Eclipse on Steam Deck OLED. It extends [Predictive 5](LOW_RATE.md). It changes where the warp samples an observed camera path. The observer itself adds no processing pass. Eclipse separately adjusts the clock and silhouette handling.

## Controller and privacy

Gamescope looks for a joystick with ABS_RX and ABS_RY using the current user's existing udev permissions. A single accessible virtual pad takes precedence over a physical one. Equal-priority ambiguity, access failure, disconnection and incomplete packets all disable assistance. A background worker handles enumeration and hotplug. Frame processing tries the device lock without waiting and drains at most four batches of 64 input events. The reader opens the device read-only and nonblocking. It masks out keys on its own descriptor and never grabs the pad, sends input or changes permissions.

The sampler keeps the last 48 in-memory snapshots, timestamped on the compositor's monotonic clock. Only aggregate state goes into the status file. State resets across app, source, mode and controller discontinuities. No raw samples or calibration files persist. Trackpads and gyro can contribute through Steam Input mappings to gamepad axes. Mouse emulation, direct gyro readings, keyboard and button sequences are outside this build. A change of trigger state (Z/RZ on virtual Xbox pads, HAT2Y/X on a physical hid-steam Deck 28de:1205) blocks learning and corrections across a 180 ms transition. The mapping of those triggers to game actions is unknown.

## Direction before regression

A constant stick has zero centred variance, so a correlation-only model can fail indefinitely. For each completed real pair with a nontrivial camera displacement, form the unit vector **d** along backward camera flow. Confirm motion with a lens fit or agreement of forward and backward translations within 20% of backward magnitude. Look for an interval with at least two right-stick samples matching **d**. Each projection on **d** must reach 0.12 with transverse component below 42% of that projection. Require a time-weighted mean of at least 0.18. Try a two-slot rendering prior (22.22 ms) then the unshifted interval. The prior is a heuristic, not a measured game latency. No speed changes, calibration gesture or per-game profile are required.

For a matched turn use the projected stick velocity in the phase integral below. While the mapping is unknown, apply 65% of the phase change with an absolute bound of 0.095 and a bound of 32% of distance to the nearest endpoint. On arrival, the implied displacement ratio must remain inside (0.38, 2.8), the domain of the GPU bridge search. A release or reversal can shorten an extrapolation by at most 52% on this path. A steady pan needs no adjustment. The camera displacement itself always comes from real images. A cut, stale history, incompatible inputs or unsupported surface leaves the visual path in control. Coincidental alignment or game-specific inertia can still introduce timing errors.

Status protocol 7 counts direction matches (pulse_turns), interpolation adjustments (input_retimed) and projection brakes (input_braked) per game. These are CPU decisions. A shader may independently reject a pixel. Closing the game resets counts. Showing Steam pauses the reader and clears samples without erasing aggregate counts. No always-on monitoring of the Steam menu.

## Refined causal estimate

The observer reads backward camera displacement and lens coefficients from two texels in a **completed** real-pair row. At each new observation it tests each stick's horizontal and vertical axes, linear and signed-square response, and nine input delays from zero to 88.9 ms. The delay is a fit to observed rendered motion, not an input latency measurement.

For a real pair [a,b], let u be the average transformed control over [a−lag,b−lag], weighted by time, and y the signed camera displacement per 11.11 ms. Each hypothesis maintains exponentially weighted moments with retention 0.966. Its gain is Σuy/Σu². Its score is the smaller of the squared cosine similarity and squared centred correlation. A constant stick cannot qualify. Agreements must survive the variance, motion dominance, change count, instantaneous fit error and competing-stick tests in `kfg_intent.hpp`. The gain can be negative, for example on an inverted axis. A quiet view supplies negative evidence. We estimate the residual speed σ from the weighted squared error of the fitted gain.

* **Bridge / Settle.** At phase t split the lag-adjusted control interval into two parts with means u₁ and u₂. For approximately collinear motion the fraction travelled is t u₁ / (t u₁ + (1−t) u₂). Reject opposite signs, insufficient motion, abrupt changes of scale, and speed differences within 2σ. Limit the correction to min(0.15, 0.44 min(t,1−t)) and weight by confidence. On a supported camera ray this replaces the visual bend estimate, avoiding double acceleration.
* **Project.** Compare the observed control over the requested future fraction with the preceding real interval. Reject if the required sample time is still in the future or the change is within σ. A supported release or reversal can shorten the projection horizon by at most 90%. It cannot start a turn, increase the horizon or reverse it. Native game simulation and registration of input stay with the game.

Only the warp gets one scalar in its otherwise unused `cut_threshold` field. The cut test itself remains unchanged. Confidence alone is insufficient to displace an image. Local motion, camera fit and the existing overlay checks still apply. If the measured GPU budget is under pressure or the real-pair estimate is unavailable, the visual path runs alone. The compositor's `input_retimed` and `input_braked` count submitted timing hints. Individual pixels may reject them. Counts are cumulative for the Gamescope process.

## Reproduce

From the kedavra directory, use a C++20 compiler, libudev development files, Vulkan, glslangValidator, SPIRV-Tools, Python 3.10+ and NumPy. Use a test host with adequate disk space for 800p raw frames. No physical input device is needed for these tests.

```bash
D=$(mktemp -d)
c++ -O3 -std=c++20 -ffast-math -fno-exceptions -Igamescope/src/kfg sched/test_intent.cpp -pthread -ludev -o "$D/test"
"$D/test"
bash predictive/compile2.sh "$D/p6"
bash predictive/trace_build.sh "$D/p6"
python3 predictive/input_replay.py "$D/constant" "$D/p6" "$D/p6" --pulse 22.5 45
python3 predictive/input_replay.py "$D/linear" "$D/p6" "$D/p6"
python3 predictive/input_replay.py "$D/inertia" "$D/p6" "$D/p6" --ads 22.5 20 25
```

The same sampled native images are passed to both clocks. The real motion field comes from Vulkan. Only the second process receives synthetic normalized axes through the offline trace tool. Each output including holds is scored against a withheld sample delayed by the clock’s current display delay (one or two ticks at the 45 cap). MAE is the average absolute RGB error on an 8-bit scale. Temporal error is the absolute change of the signed green-channel residual. Each run uses a deterministic two-second sequence. The negative rate argument selects unrelated synthetic input at that absolute rate. Neither the hardware device reader nor physical frame times are exercised by the replay.

The linear scenario assumes a two-tick lag. The inertia scenario uses a four-tick lag, fractional-power response, an inverted axis, a separate foreground, changed sensitivity and recoil. They exercise specific hypotheses, not a population of games. Other calibration curves, cutscenes, aim assist, an unreported mode change or accidental correlations can still produce errors. Confirm on-device with the same game save, input mapping, refresh, thermal state, TDP and route, using a separate instrumented control build for an off/on/off comparison. Compare native FPS, presentation repeats, power, PACE, visible corrections and camera response separately.

## Eclipse presentation clock and visibility

The Decky controller requests the compositor's half-refresh ceiling. On the 90 Hz display the 45 FPS cap is independent of observed source cadence. Three consecutive intervals spanning 3–5 display slots switch to two slots of presentation delay. A two-slot arrival restores one. If it coincides with the previously owed real frame, the compositor presents that real frame first and releases the next one on the following slot. This trades one tick (11.11 ms at 90 Hz) for more samples between real endpoints. Projection remains bounded and discontinuities still allow holds. 90 unique visible frames per second are not guaranteed.

For substantial warps the shader checks asymmetric spatial support in both real images before pulling a stable foreground away from its screen location. At a suspected copy of that foreground, a visible alternate endpoint can replace the contaminated sample. For long bridges with distinct opponent colours the shader uses two bounded searches along the estimated camera direction (2 through 128 px). Where both sides show a crossing, the estimated phase L/(L+R) chooses which real surface to keep. This is a local visibility heuristic. Independent fast objects, low-contrast cloth, particles and newly revealed regions remain ambiguous. These tests cost texture reads and registers.

To reproduce the separate occlusion tests from this branch, after the commands above run the following. Build the P5 control in a separate checkout at 791a0b24f3c513df6d80db276128af9f583701d8 using its compile2.sh and trace_build.sh. The 30 FPS ceiling keeps the clock common across builds, isolating the visual changes. The 45 FPS run uses the actual requested ceiling. Score against each clock's delayed sample with --clock and report delay separately. Do not compare delayed errors as latency measurements.

```bash
python3 predictive/occlusion.py "$D"
for model in p5 p6; do
  python3 predictive/low.py "$D" "$model" cloak cross
  python3 predictive/low.py "$D" "$model" cloak cross --cap45 --clock
done
```
