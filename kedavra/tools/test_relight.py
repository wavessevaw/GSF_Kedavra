#!/usr/bin/env python3
"""Kedavra Relight: the CPU twin of shaders/kfg_post.comp relight().

--check  identity, contact-vs-edge, HUD guard, and that this is not a tone curve.
--examples  write a comparison sheet (source, global contrast, Clarity, Relight).
"""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
SHADER = ROOT / "shaders" / "kfg_post.comp"
HEADER = ROOT / "engine" / "kfg_post.h"
LUMA = np.array([0.2126, 0.7152, 0.0722], np.float64)


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def radius(nominal, height):
    return max(int(np.floor(nominal * height / 800.0 + 0.5)), 1)


def shift(field, dx, dy):
    h, w = field.shape[:2]
    ys = np.clip(np.arange(h)[:, None] + dy, 0, h - 1)
    xs = np.clip(np.arange(w)[None, :] + dx, 0, w - 1)
    return field[ys, xs]


def relight(rgb):
    """sRGB in, sRGB out. Matches the Vulkan grade exactly on integer taps."""
    rgb = np.clip(rgb.astype(np.float64), 0.0, 1.0)
    lin = rgb * rgb
    y = lin @ LUMA

    def at_luma(dx, dy):
        samp = np.clip(np.stack([shift(rgb[:, :, c], dx, dy) for c in range(3)], -1), 0.0, 1.0)
        return (samp * samp) @ LUMA

    yL, yR = at_luma(-1, 0), at_luma(1, 0)
    yU, yD = at_luma(0, -1), at_luma(0, 1)
    fine = 0.25 * (yL + yR + yU + yD)
    H = y - fine
    slope = np.maximum(np.maximum(np.abs(y - yL), np.abs(y - yR)), np.maximum(np.abs(y - yU), np.abs(y - yD)))
    hgt = rgb.shape[0]
    rm, rb = radius(8, hgt), radius(48, hgt)

    def ring(r):
        q = max((r * 3) // 4, 1)
        acc = np.zeros_like(y)
        above = np.zeros_like(y)
        for dx, dy in ((r, 0), (-r, 0), (0, r), (0, -r), (q, q), (-q, q), (q, -q), (-q, -q)):
            v = at_luma(dx, dy)
            acc += v
            above += (v > y + 0.02).astype(np.float64)
        return acc, above

    med_sum, above_m = ring(rm)
    broad_sum, above_b = ring(rb)
    med, broad = med_sum * 0.125, broad_sum * 0.125
    frac = (above_m + above_b) * (1.0 / 16.0)
    max_n = np.maximum(np.maximum(yL, yR), np.maximum(yU, yD))
    spec = smoothstep(0.03, 0.10, y - max_n) * smoothstep(0.06, 0.18, y - med)
    vary = np.abs(med - broad) + np.abs(H)
    diffuse_hi = (smoothstep(0.42, 0.70, broad) * smoothstep(0.50, 0.82, y) * (1.0 - spec) *
                  smoothstep(0.008, 0.03, vary))
    d_hi = np.clip(-0.22 * diffuse_hi * (y - 0.48), -0.070, 0.0)
    d_spec = 0.28 * spec * np.clip(y - max_n, 0.0, 0.16)
    crevice = (smoothstep(0.62, 0.88, frac) * smoothstep(0.015, 0.08, med - y) *
               smoothstep(0.06, 0.22, broad))
    d_contact = -0.10 * crevice
    in_shadow = 1.0 - smoothstep(0.05, 0.28, broad)
    noisy = smoothstep(0.03, 0.10, np.abs(H))
    micro = smoothstep(0.004, 0.03, np.abs(H))
    d_shadow = np.clip(in_shadow * micro * (1.0 - noisy) * 0.90 * H, -0.040, 0.040)
    form = smoothstep(0.0008, 0.0035, slope) * (1.0 - smoothstep(0.09, 0.20, slope)) * (1.0 - noisy)
    d_form = np.clip(0.90 * form * (y - broad), -0.065, 0.065)
    shade = smoothstep(0.008, 0.03, slope) * (1.0 - smoothstep(0.10, 0.22, slope))
    d_fine = np.clip(0.25 * shade * (1.0 - noisy) * H, -0.020, 0.020) * (1.0 - 0.70 * in_shadow)
    chroma = rgb.max(-1) - rgb.min(-1)
    hud = smoothstep(0.18, 0.50, slope) * (1.0 - smoothstep(0.04, 0.16, chroma))
    mx, mn = lin.max(-1), lin.min(-1)
    skin = (smoothstep(0.02, 0.08, lin[:, :, 0] - lin[:, :, 1]) * smoothstep(0.0, 0.04, lin[:, :, 1] - lin[:, :, 2]) *
            (1.0 - smoothstep(0.45, 0.75, mx - mn)))
    delta = (d_hi + d_spec + d_contact + d_shadow + d_form + d_fine) * (1.0 - hud)
    delta *= (1.0 - skin) + 0.65 * skin  # mix(1, 0.45, skin)
    y_out = np.clip(y + delta, 0.0, 1.0)
    scale = np.where(y < 1.0e-4, 1.0, np.minimum(y_out / np.maximum(y, 1.0e-12), 3.0))
    return np.sqrt(np.clip(lin * scale[..., None], 0.0, 1.0))


def Y(rgb):
    rgb = np.clip(rgb, 0.0, 1.0)
    return (rgb * rgb) @ LUMA


def gray(lin):
    s = np.sqrt(np.clip(lin, 0.0, 1.0))
    return np.stack([s, s, s], -1)


def clarity(rgb):
    def at(dx, dy):
        return np.stack([shift(rgb[:, :, c], dx, dy) for c in range(3)], -1)
    surround = (at(2, 0) + at(-2, 0) + at(0, 2) + at(0, -2)) * 0.25
    detail = (rgb - surround) @ LUMA
    mid = 1.0 - np.abs((rgb @ LUMA) * 2.0 - 1.0)
    return np.clip(rgb + detail[..., None] * mid[..., None] * 0.4, 0.0, 1.0)


def global_contrast(rgb):
    return np.clip((rgb - 0.5) * 1.25 + 0.5, 0.0, 1.0)


def check_shader_text():
    comp = SHADER.read_text()
    header = HEADER.read_text()
    for token in (
        "RELIGHT_COEFFS contact=0.10 spec=0.28 hi=0.22 form=0.90 shadow=0.90 fine=0.25 skin=0.65 broad=48",
        "#define G_RELIGHT       (1 << 16)",
        "if ((fx & G_RELIGHT) != 0)",
        "kfg_post_after_generation",
    ):
        # the last token is not in the shader; checked in the header path below
        if token == "kfg_post_after_generation":
            continue
        if token not in comp:
            raise SystemExit(f"shader missing {token}")
    if "#define KFG_GRADE_RELIGHT        (1u << 16)" not in header:
        raise SystemExit("header missing relight bit")
    if '{ "relight", KFG_POST_GRADE, KFG_GRADE_RELIGHT }' not in header:
        raise SystemExit("header missing relight name")
    # Relight must not retarget the after-generation path.
    if "KFG_GRADE_RELIGHT" in header.split("kfg_post_after_generation")[1].split("kfg_post_for_transfer")[0]:
        raise SystemExit("relight must not change after-generation placement")


def check():
    check_shader_text()
    flat = gray(np.full((48, 64), 0.40))
    err = np.max(np.abs(relight(flat) - flat))
    if err > 1e-6:
        raise SystemExit(f"flat field moved {err}")
    white = gray(np.full((32, 32), 1.0))
    if np.max(np.abs(relight(white) - white)) > 1e-6:
        raise SystemExit("flat white was compressed; a flat is not a diffuse highlight")
    night = gray(np.full((32, 32), 0.02))
    if np.max(np.abs(Y(relight(night)) - Y(night))) > 1e-6:
        raise SystemExit("flat night scene was lifted")
    if np.max(np.abs(global_contrast(flat) - flat)) < 1e-3:
        raise SystemExit("contrast control did not change a flat")

    h, w = 800, 220
    ramp = np.linspace(0.12, 0.72, w)[None, :].repeat(h, 0)
    img = gray(ramp)
    out = relight(img)
    rb = radius(48, h)
    interior = np.abs(out[rb + 2:-rb - 2, rb + 2:-rb - 2] - img[rb + 2:-rb - 2, rb + 2:-rb - 2])
    if interior.max() > 1e-5:
        raise SystemExit(f"affine ramp moved {interior.max()}")

    dent = gray(np.full((h, w), 0.55))
    dent_lin = Y(dent)
    # 3x3 hole, smaller than the medium ring, so the center is a crevice.
    hole = dent.copy()
    hole[398:401, 108:111] = np.sqrt(0.18)
    crev = relight(hole)
    drop = float(Y(hole)[399, 109] - Y(crev)[399, 109])
    if drop < 0.02:
        raise SystemExit(f"crevice did not darken ({drop})")

    step = gray(np.where(np.arange(w)[None, :] < w // 2, 0.22, 0.55).repeat(h, 0))
    stepped = relight(step)
    edge_drop = float(Y(step)[399, w // 2 - 1] - Y(stepped)[399, w // 2 - 1])
    if drop < edge_drop + 0.015:
        raise SystemExit(f"edge darkened like a crevice ({edge_drop} vs {drop})")

    # Same center luma, two neighborhoods.
    a = gray(np.full((h, w), 0.30))
    b = gray(np.full((h, w), 0.62))
    b[398:401, 108:111] = np.sqrt(0.30)
    da = float(Y(relight(a))[399, 109] - 0.30)
    db = float(Y(relight(b))[399, 109] - 0.30)
    if abs(da - db) < 0.015:
        raise SystemExit(f"same luma got the same correction ({da}, {db})")

    hud = gray(np.full((h, w), 0.60))
    hud[400, 80:140] = np.sqrt(0.15)  # one-pixel dark stroke: a crevice, but low-chroma
    hud_out = relight(hud)
    stroke = float(Y(hud)[400, 110] - Y(hud_out)[400, 110])
    if stroke > 0.02:
        raise SystemExit(f"low-chroma stroke was darkened like a crevice ({stroke})")

    # A soft shaded sphere is not Clarity. Compare deltas.
    yy, xx = np.mgrid[0:h, 0:w]
    r = np.sqrt((yy - 400) ** 2 + (xx - 110) ** 2)
    ndot = np.clip(0.35 + 0.65 * (110 - xx) / 18.0, 0.0, 1.0)
    sph = gray(np.where(r < 18, 0.18 + 0.55 * ndot, 0.12))
    d_rel = (Y(relight(sph)) - Y(sph))[370:430, 70:150]
    d_cla = (Y(clarity(sph)) - Y(sph))[370:430, 70:150]
    if np.std(d_rel) < 1e-4:
        raise SystemExit("sphere shading was left unchanged")
    corr = np.corrcoef(d_rel.ravel(), d_cla.ravel())[0, 1]
    if corr > 0.98:
        raise SystemExit(f"relight delta matches clarity ({corr})")
    print(f"ok crevice_drop={drop:.4f} edge_drop={edge_drop:.4f} same_luma={da:.4f}/{db:.4f} "
          f"sphere_std={d_rel.std():.4f} clarity_corr={corr:.3f}")


def _label(draw, xy, text):
    draw.text(xy, text, fill=(240, 240, 240))


def examples(path: Path):
    h, w = 800, 420
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float64)
    scenes = []

    # Stone form: broad shading plus grooves narrower than the medium ring.
    stone = 0.22 + 0.38 * np.clip((xx - 40) / 280.0, 0, 1)
    stone += 0.08 * np.sin(yy / 90.0)
    groove = (np.abs((yy % 36) - 4) < 1.2) | (np.abs((xx % 52) - 6) < 1.2)
    stone = np.where(groove, stone * 0.55, stone)
    scenes.append(("stone", gray(np.clip(stone, 0, 1))))

    # Specular beads on a bright, slightly uneven wall.
    wall = 0.62 + 0.12 * np.sin(xx / 70.0) * np.cos(yy / 110.0)
    wall += 0.018 * np.sin(xx / 3.0) * np.sin(yy / 2.7)
    beads = ((xx - 210) ** 2 + (yy - 400) ** 2 < 9) | ((xx - 250) ** 2 + (yy - 430) ** 2 < 4)
    wall = np.where(beads, 0.97, wall)
    scenes.append(("highlight", gray(np.clip(wall, 0, 1))))

    # Night: low base, medium blotches, fine grain. Mean must stay dark.
    rng = np.random.default_rng(8)
    night = 0.035 + 0.02 * np.sin(xx / 30.0) * np.sin(yy / 24.0)
    night += 0.008 * rng.standard_normal((h, w))
    scenes.append(("night", gray(np.clip(night, 0, 0.2))))

    # HUD-like strokes.
    hud = np.zeros((h, w, 3), np.float64)
    hud[360:440, 140:148] = 1
    hud[360:368, 140:200] = 1
    hud[396:404, 160:220] = 1
    hud[360:440, 230:238] = (0.85, 0.15, 0.12)  # a saturated mark, not protected as gray text
    scenes.append(("hud", hud))

    face = np.sqrt((yy - 400) ** 2 / 1.3 + (xx - 210) ** 2)
    shade = np.clip(1.0 - face / 150.0, 0, 1) ** 1.4
    skin = np.zeros((h, w, 3), np.float64)
    skin[:, :, 0] = 0.10 + 0.55 * shade
    skin[:, :, 1] = 0.06 + 0.36 * shade
    skin[:, :, 2] = 0.05 + 0.28 * shade
    scenes.append(("skin", np.clip(skin, 0, 1)))

    from PIL import Image, ImageDraw
    panels = []
    stats = []
    crop = (slice(330, 530), slice(80, 340))
    for name, src in scenes:
        cols = [src, global_contrast(src), clarity(src), relight(src)]
        stats.append((name, float(Y(src).mean()), float(Y(cols[-1]).mean()),
                      float(np.mean(np.abs(Y(cols[-1]) - Y(src))))))
        row = np.concatenate([np.clip(c[crop] * 255.0 + 0.5, 0, 255).astype(np.uint8) for c in cols], 1)
        panels.append(row)
    sheet = np.concatenate(panels, 0)
    image = Image.fromarray(sheet, "RGB")
    draw = ImageDraw.Draw(image)
    draw.text((8, 6), "source    contrast    clarity    relight", fill=(255, 220, 80))
    path.parent.mkdir(parents=True, exist_ok=True)
    image.save(path)
    print(path)
    for name, before, after, mad in stats:
        print(f"  {name}: mean {before:.4f} -> {after:.4f}  mean|dY| {mad:.4f}")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--check", action="store_true")
    p.add_argument("--examples", type=Path)
    args = p.parse_args()
    if args.check or not args.examples:
        check()
    if args.examples:
        examples(args.examples)


if __name__ == "__main__":
    main()
