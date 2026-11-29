#!/usr/bin/env python3
"""Shader-side checks for the 4.0.1-pre.1 phase FIR. Not an image-quality test."""
import pathlib
import re
import sys

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parents[1]
SHADER = (ROOT / "shaders" / "kfg_sr_merge.comp").read_text()
HOST = (ROOT / "gamescope" / "src" / "kfg" / "kfg.cpp").read_text()
K = np.array([-2, -1, 0, 1, 2], np.float64)
PHASE_F = np.array([0.1, 0.3, 0.5, 0.7, 0.9])


def weights():
    block = SHADER.split("const float s8Fw[25]", 1)[1].split(");", 1)[0]
    nums = [float(x) for x in re.findall(r"[-+]?\d+\.\d+", block)]
    if len(nums) != 25:
        raise SystemExit(f"expected 25 weights, got {len(nums)}")
    return np.array(nums, np.float64).reshape(5, 5)


def main():
    w = weights()
    if np.max(np.abs(w.sum(1) - 1)) > 1e-8:
        raise SystemExit(f"DC constraint failed: {w.sum(1)}")
    moment = w @ K
    if np.max(np.abs(moment - PHASE_F)) > 1e-8:
        raise SystemExit(f"moment constraint failed: {moment}")
    # Every pixel the cascade updates stays inside the loaded 32x32 source tile.
    worst_lo, worst_hi = 99, -99
    for p in range(-6, 26):
        q = (p + 0.5) * 0.8 - 0.5
        i = int(np.floor(q))
        worst_lo = min(worst_lo, i - 2)
        worst_hi = max(worst_hi, i + 2)
        phase = 4 - (p % 5)
        f = q - np.floor(q)
        expect = int(np.clip(np.rint((f - 0.1) / 0.2), 0, 4))
        if p >= 0 and phase != expect:
            raise SystemExit(f"phase map mismatch at {p}: {phase} != {expect}")
    if not (-8 <= worst_lo and worst_hi <= 23):
        raise SystemExit(f"FIR taps [{worst_lo}, {worst_hi}] leave the 32x32 tile")
    if "s8Tap" not in SHADER or "clamp(p, ivec2(-8), ivec2(23))" not in SHADER:
        raise SystemExit("LDS tap clamp missing")
    if "cv_kfg_sr81" not in HOST or "p.flags=3 | (cv_kfg_sr81 ? 16 : 0)" not in HOST:
        raise SystemExit("SR.8.1 rollback flag is not wired")
    if "(u_flags & 16u) == 0u" not in SHADER:
        raise SystemExit("shader does not honour the rollback bit")
    # Shared-memory layout is unchanged from SR.8.1.
    for name, count in (("s8Src[32*32]", 1), ("s8Base[36*36]", 1), ("s8Guide[36*36]", 1),
                        ("s8Field[36*36]", 1), ("s8Next[36*36]", 1), ("s8Tmp[36*28]", 1),
                        ("s8R[28*28]", 1)):
        if SHADER.count(name) != count:
            raise SystemExit(f"shared declaration changed: {name}")
    print("phase FIR constraints, tile reach, rollback bit and LDS layout: ok")
    print(f"taps [{worst_lo}, {worst_hi}]")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(exc, file=sys.stderr)
        raise
