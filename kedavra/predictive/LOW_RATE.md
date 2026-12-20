# Predictive 5 on Lite

The compositor uses the display grid to measure the duration of a completed pair. Above 1/30 s per real pair, the warp has additional visibility checks. A missed arrival can also qualify a pending projection. The ordinary 30 and 45 FPS paths on a 90 Hz display keep their previous deadlines.

* During a turn a projected ray is evaluated at the requested time if perspective and local motion agree. A displacement measured over four slots is a velocity of one quarter that displacement per slot. The unobserved horizon is bounded. An inconsistent path keeps a more conservative horizon.
* The source and destination tests are different. A stationary reticle can disappear from its own location or get carried into another one. The warp tests the footprint and refuses a stationary source at a mixed-motion edge. Two disagreeing inputs reduce reliance on an unsupported projected texture.
* A highly separated foreground colour can cross a destination between two real frames. For a locally translating boundary, distances L and R to the opposite colour put the crossing at L/(L+R). Estimate them at radii 2, 4, 8 and 16 in both directions along camera motion. The rule only applies on high opponent-colour contrast with sufficient motion. It can fail on similarly coloured objects, transparency, fine repeating patterns and sudden reversals.
* The low-contrast correction keeps identical samples untouched, including signed scRGB. A fit covers only supported camera motion. Unseen content remains uncertain.
* On the 90 Hz grid with a 45 FPS request, a prior four- or five-slot pair can now support a second projection when a source is late. This requires a completed perspective fit, no cut, no quiet frame and no observed analysis or warp pressure. No generated image feeds a subsequent prediction. Missing metadata, a late fence or pressure can still cause repetition.

Gamescope uses specialization ID 0 of the warp shader for five cached pipeline keys. Keys 1 and 3 cover ordinary bridge and settle, 2 covers both on long pairs, 4 and 5 handle long and ordinary projections. The keys reuse the existing layer-count field only for this compute module. No extra full-resolution image, semaphore or readback submission is needed. When checking the extra projection, the compositor reads two FP16 values from the same completed statistics row it already inspected. The more expensive long bridge must still be profiled on hardware.

## Offline A/B from this directory's parent

Use a fresh absolute output directory, C11, C++17, glslangValidator, spirv-val, Vulkan headers and loader, a timestamp-capable ICD, Python 3 and NumPy. Set P4 to the absolute path of the kedavra directory from commit a4497a257e3235977073ea3aa455092f1f38af81. No game process or privileged access is needed for replay.

```bash
D=$(mktemp -d)
bash "$P4/predictive/compile2.sh" "$D/p4"
bash predictive/compile2.sh "$D/p5"
bash predictive/trace_build.sh "$D/p4" "$P4/gamescope/src/kfg" p4
bash predictive/trace_build.sh "$D/p5"
for model in p4 p5; do
    python3 predictive/low.py "$D" "$model"
    python3 predictive/low.py "$D" "$model" --cap45 --quick
done
python3 predictive/low_checks.py "$D" p4 p5
python3 predictive/low_checks.py "$D" p4 p5 --cap45
python3 predictive/low_report.py "$D" p4 p5
python3 predictive/low_report.py "$D" p4 p5 --cap45
python3 predictive/long_checks.py "$D" p4 p5
```

The optional game data uses DSDA-Doom 0.29.0, Freedoom 0.13.0 IWADs with their own DEMO1 and FFmpeg. Set IWADS to the directory containing freedoom1.wad and freedoom2.wad. The game has a 35 Hz logic clock and its own uncapped renderer. The 90 Hz samples are lossless offline captures. They do not measure display rate.

```bash
for i in 1 2; do
    python3 predictive/capture_low.py "$IWADS/freedoom$i.wad" "$D/demo$i" --clips "$D/low"
done
for model in p4 p5; do
    python3 predictive/low.py "$D" "$model" freedoom1 freedoom2 freedoom1b freedoom2b
    python3 predictive/low.py "$D" "$model" freedoom1 freedoom2 --cap45 --quick
done
python3 predictive/low_checks.py "$D" p4 p5 --games
python3 predictive/low_checks.py "$D" p4 p5 --games --cap45
python3 predictive/low_report.py "$D" p4 p5
```

## Interpretation

Each reference clip is 1280 × 800 RGBA8. The first possible arrival slot is ceil(90 i / source_fps). Only those real images reach the Vulkan process. The C++ clock uses the production scheduler with the previous submission completed, without timing pressure. The scorer includes real and repeated slots after the first two intervals. It uses a fixed reference delay of two slots at cap 30 and one at cap 45, even during a cut. This can penalize an immediate real-frame fallback. The output ends at the last source arrival. Extra stress cases late1 and late2, when supplied, treat 35 Hz images as successive 90 Hz indices and are reported separately.

RGB MAE uses code units out of 255. Bad32 counts pixels with any channel error above 32. Temporal-G is the mean absolute change in signed green residual. Grid32 counts residual jumps over 32 at horizontal and vertical four-pixel boundaries. This proxy includes real high-frequency texture errors. Ghost and missing are false positives and negatives from a red-minus-blue threshold of 56 on the controlled foreground. The game clips have no such mask. Repeat counts byte-identical adjacent outputs. None of these metrics measures physical scanout, latency, GPU load or human perception.

For static AMD code generation, compile compile_variant.c against libvulkan. With an offline-capable RADV installation and its Radeon ICD selected, set RADV_FORCE_FAMILY=vangogh, RADV_DEBUG=shaderstats and MESA_SHADER_CACHE_DISABLE=true. Supply the warp SPIR-V path and the key (0 for P4, 1 through 5 for P5). This creates a compute pipeline without submitting work.
