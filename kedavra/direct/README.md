# Eclipse Direct · 3.0.0

The Vulkan producer and Gamescope consumer are separate Linux processes. Decky
registers a per-user manifest with an environment gate and removes it on unload.
Enable Eclipse on the library page of a supported offline Steam game without
anti-cheat. The plugin scopes the enable variable to that game through
Steam's client API. No manual command is needed. A running process must
restart before Vulkan can discover the layer. The optical path works without it.
Do not install an unconditional Vulkan layer on the host.

## Source and timing

* The producer tracks image and view metadata, ordinary or imageless framebuffers,
  single-subpass render passes and dynamic rendering. It also tracks swapchain
  images only if the existing usage flags permit reads. No usage bits are forced.
* The pass must be full extent, one layer, single sample and use STORE. The layer
  accepts one RGBA8 or BGRA8 attachment and an optional second RG16F candidate.
  It requires a cleared, copyable D16, D24S8, D32F or D32FS8 attachment.
  Combined depth and stencil require a common layout. Depth clears of 0 and
  1 are interpreted as far. Unusual clear conventions can defeat this heuristic.
  Earlier prepasses, LOAD-only depth, untracked resources, MSAA, subpasses,
  split G-buffers and postprocessing can leave no useful candidates.
* Only primary ONE_TIME_SUBMIT commands in unprotected pools are eligible.
  One stored pass per recording, up to three live staging slots. Both layout
  transitions and the copies precede subsequent commands in the same buffer.
  The original submission and semaphores pass through. A private empty
  submission fences earlier work on the same queue. A worker reads only
  completed, coherent cached memory. It never waits on the game thread.
  The GPU copies and barriers still cost time. CPU submission and memory
  allocation can also affect latency.
* A same-UID local Unix SEQPACKET socket is scoped to the Steam app ID.
  The game sends only sparse luma, proximity, validity and optional velocity.
  It requires a shared Linux networking namespace. The receiver rejects
  mismatched extent, stale (>130 ms), malformed, future and reordered records.
  Serial numbers refer to capture submission, never to actual display flips.
  At 1280 × 800, D32F and RGBA8, a capture copies 8,192,000 bytes. With RG16F
  it copies 12,288,000. Three full staging slots then use 36,864,000 bytes
  before driver overhead. Records are 92,200 or 115,240 bytes. The latest
  three fit in a 276,480 or 345,600 byte atlas per ring slot. Captures can
  exceed one per frame if multiple command buffers match.
* During normal real-pair analysis the final STATS group tests 256 spatially
  distributed luma witnesses against both real images. The two independent
  best candidates must be distinct, ordered, sufficiently accurate, separated
  from the alternatives and belong to a changing scene. Cuts reject the pair.
  This is evidence of identity, never an exact Steam compositor commit ID.
  The tag is stored in texel 262 of the extended Gamescope stats row. The
  standalone optical ABI still uses 262 texels and never requests Direct.
* A sampled proximity code is sqrt(abs(depth-clear)), quantized to 16 bits.
  Samples at depth discontinuities are discarded. The shader requires
  spatial agreement across a nine-point neighbourhood to hold stationary
  detail. Where an occluder blocks only one endpoint it can select the visible
  side. RG16F half bits are preserved on a 96 × 60 grid. Each axis is tested
  against measured backward flow for sign and pixel, UV or half-screen scale.
  Unverified axes are zero. The B vector must also agree locally with the
  actual images or an occlusion witness. When the B landing is hidden, the
  preceding field must corroborate its displacement. This never projects
  beyond the two source times. These are conservative heuristics and can fail.
* WARP specialization 7 is optical. Pair specialization 1 enables the optional
  atlas using the existing pipeline keys. No additional output queue or new
  display phase is introduced. If Oracle pauses or the pair fails verification,
  normal interpolation continues. After 24 checked pairs without a match or
  96 packets without progress, capture backs off for 5 s. Pressure can pause
  it for 1 s. The existing HUD, timing, input model and SteamOS TDP are separate.

## Reproduce

From the kedavra directory, on Linux x86-64, use a C++17 compiler, Vulkan headers
and loader, glslangValidator, spirv-val, Cairo, Python 3 and NumPy. Pillow and
DejaVu Sans are used for the optional comparison image.

```sh
bash direct/build.sh /path/to/deck/direct
bash direct/tests/check.sh /tmp/eclipse-check /path/to/interp.2/kedavra
python3 direct/tests/compare.py /tmp/eclipse-check /tmp/compare.png
```

Use a software ICD for the headless test where graphics family 0 supports Vulkan
1.3, a non-root account and a fresh output directory. With no second argument
the script omits the prior-version comparison. The capture test uses actual
Vulkan attachment clears, not a game. It exercises the loader, copies, worker
and socket. It records received grids for a separate, synchronous replay of
the real compute kernels. The foliage test feeds synthetic layer labels through
the same matcher. Test output frames are not timing measurements. See
gamescope/apply.sh for source integration and the packaged Decky installer
for the reversible runtime. Build/test host dependencies are absent from the
Decky ZIP.

## Frame reconstruction and input

* Direct works at the level of a **real pair**. The image solver, the
  timing model and the visibility network also work when capture fails.
  See [Continuum](../predictive/vector/INTERPOLATION.md) for pair timing.
* During an SDR turn, a slowly moving foreground surface can contradict the
  camera fit. Four interior probes, two cross checks and a component-wise
  median test the velocity. Two textured locations must agree across the
  actual images before that surface may screen a camera ray. This is a
  local test, independent of title, object type and position on screen.
* Each 8 × 8 workgroup retains 256 bytes of packed guidance. Only disputed
  samples with five or more neighbours can be corrected. The original
  full-precision colour stays in the lane. The test protects matching
  fixed details and the centre sight. The extra checks yield under pressure.
  Source frames, cuts and HDR skip the impulse correction. It may still
  soften a genuine isolated highlight or miss one at a tile corner.
* The input reader consumes complete reports from one controller, timestamps
  the drain against CLOCK_MONOTONIC and allows a 32 ms maximum gap for a
  split packet. A SYN_DROPPED still invalidates history. No additional input
  is sent to the game. Trigger changes suspend phase adjustments.
* For a reproducible optical-only stress run after check.sh use
  `python3 direct/tests/edges.py /tmp/eclipse-check/sweep /tmp/eclipse-check/final`.
  Requires Linux, NumPy and OpenCV. Extra shader directories compare the
  same display slots. The test reports synthetic luma MAE and counts
  wrong, isolated extrema (eight neighbours, excursion >35 in the result,
  <10 in the reference, absolute error >35) and the converse, missed extrema.
  The silhouette band spans six pixels each side. The outside region spans
  50 pixels. These proxies include sampling error. They do not measure panel
  latency, memory bandwidth, frame time, power or in-game image quality.
