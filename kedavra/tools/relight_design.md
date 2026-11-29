# Kedavra Relight

Experimental SDR grade. It is not DLSS 5, and it does not claim that resemblance.

## What the public pictures actually support

No uncompressed, pixel-aligned DLSS 5 ON/OFF pair was available for this pass. The notes below mix NVIDIA's published description of *Where Winds Meet* with a compressed Hogwarts side-by-side (AKIBA PC Hotline, overlays included, registration not verified). Those are observations, not a fitted tone curve.

Reported, and used as design targets:

- Bright diffuse areas lose some glare while small specular marks stay.
- Creases and grout get darker. The interior of a large shadow is not globally crushed.
- Shadow masses pick up a little internal structure. A dark scene does not get brighter.
- The same luminance is treated differently in a crease than on a flat wall.
- Color is not pushed warmer, colder, or more saturated. Skin is not a place to invent a new grade.

Not attempted, because an RGB grade cannot do them: subsurface scattering, new reflections, semantic materials, path-traced bounce, neural denoising.

## Operator

Encoded sRGB is squared and dotted with BT.709. That gamma-2 stand-in is what both the center and the taps use, so a flat field stays a flat field. Output RGB is the squared color scaled by `Yout / Y` and square-rooted, which keeps chromaticity until a channel hits 0 or 1.

```
L = broad + medium + fine
Lout = L + dHi + dSpec + dContact + dShadow + dForm + dFine
```

Taps, all integer so they land on texel centers inside the existing sampled image. No new buffer, no history.

- Fine: the four axis neighbours.
- Medium: 8-tap ring, nominal radius 8 scaled by `height/800`.
- Broad: 8-tap ring, nominal radius 48, same scale. A 16px window was tried. On a face-sized falloff the 4-vs-16 band is about 0.005 and does not read. 48 is the smallest ring that moves that falloff. It is still 16 fetches, not a blur pyramid.

Terms, all zero on a flat field and on an interior affine ramp (`y == broad`, Laplacian 0):

- **Contact.** Fraction of the 16 ring taps above `y + 0.02`, times how far the medium ring sits above the pixel, times a broad-light gate. A half-plane edge is about half the ring and gets nothing. A groove narrower than the medium ring gets about `-0.10`.
- **Specular.** The pixel must be above every near neighbour and above the medium ring. A bright rim beside a groove fails that and is not lifted.
- **Diffuse highlight.** Broad and local luminance both high, some local variation, and not a specular bead. Shoulder coefficient 0.22, clamped to `-0.07`. A flat white field has no variation, so it is not compressed.
- **Form.** `0.90 * (y - broad)` where the slope is gentle (`0.0008…0.20`) and the fine residual is not noise. Hard edges and flat tile centres are left alone, which is what stops the grout from growing a bright rim.
- **Shadow micro.** A bounded slice of the fine residual, only while the broad ring is dark, and not on salt noise. It does not lift the broad level.
- **Fine.** A smaller residual on moderate slopes, reduced again in shadow so it does not stack with the shadow term or with Kedavra Focus.

Low-chroma, high-slope pixels (a one-pixel HUD stroke) scale the whole delta by 0. Colored HUD marks are not detected. Skin-like `R > G > B` with limited saturation keeps 65% of the delta. Pure black stays black: a ratio cannot invent light in a clipped pixel.

## Where it runs

`relight` is grade bit 16 in the existing `kfg_post` dispatch. Off means the bit is clear: the function is not called, and a profile with nothing else still dispatches nothing.

It follows the other grade looks, not Focus. With frame generation on, the source is graded once into the ring. Generated frames inherit it. It is not applied a second time on the presented frame. Motion analysis therefore sees the graded source, the same way it already sees Clarity. Focus is still the only after-generation pass, so turning Relight on does not move Focus or the other filters onto the presented-frame path.

HDR10 PQ and scRGB clear the grade word, so Relight does not run. Native 800p and 640p both scale the radii from the frame height. Super Resolution is untouched and still runs as SR.8.1 Intensive.

## Cost

No neural net, no history, no depth, no extra image. Zero extra dispatches when another grade effect is already on. One grade dispatch when Relight is the only effect. Twenty texel fetches (4 + 8 + 8) and gamma-2 multiplies.

The full post-shader SPIR-V grew from 4267 to 5062 instructions (`+795`) at the module level. The added body runs only when bit 16 is set. That is not a Steam Deck time. The 0.15 ms / 0.30 ms figures in the brief are targets, not measurements. The 48px ring is the likely cost.

## What the synthetic sheet shows

`tools/test_relight.py --examples` writes source, a global contrast curve, the existing Clarity grade, and Relight.

- Flats, flat white, flat night, and interior ramps stay put (below `1e-5`).
- A 3×3 dent darkens by 0.10 in gamma-2 luminance. The dark side of a step does not.
- A one-pixel gray stroke on a bright field is not treated as a dent.
- Two pixels at luminance 0.30, one in a flat field and one in a bright surround, differ by 0.10.
- On the sheet, grout deepens without the global crush of the contrast column. Night blotches separate a little and the mean stays near 0.035. The HUD glyph matches the source. Skin modeling is mild. Clarity remains the sharper, grainier of the two local operators (sphere delta correlation about 0.18).

This is a lighting bias, not a restoration. It will not match DLSS 5 on foliage, wax, or ears.
