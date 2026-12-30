# SPDX-License-Identifier: GPL-3.0-or-later
"""Side-by-side in time. Keep presentation delays, missed slots and startup intact."""
from pathlib import Path
import subprocess
import sys

import cv2 as cv
import numpy as np

from replay102 import frames

CASES = {"rush90-25", "rush90-27", "rush90-30", "rush90-surge", "snap90-25", "mix90-27"}
SCENES = {"rush90": "240 deg/s turn", "snap90": "360 deg/s turn", "mix90": "180 deg/s turn + translation"}
WIDTH, STRIP, CROP, Y = 1280, 32, 240, 280
HEIGHT = 3 * (STRIP + CROP)
SLOTS, HZ = 64, 90


def label(dst, x, text, color=(238, 239, 246), scale=.54):
    cv.putText(dst, text, (x, 22), cv.FONT_HERSHEY_DUPLEX, scale, color, 1, cv.LINE_AA)


def capture(model, key):
    from angles import measure
    measure(model,key)
    if key not in CASES:
        return
    cv.setNumThreads(1)
    scene, rate = key.split("-")
    dest = Path(model) / key
    sequences = [frames(Path("visual") / (scene + ".raw")),
                 frames(Path("base") / (key + ".raw")), frames(dest.with_suffix(".raw"))]
    # replay102 emits up to and including the last actual arrival. At some
    # rates this is one or three ticks before the end of the source file.
    end = len(sequences[1])
    if len(sequences[0]) != SLOTS or end != len(sequences[2]) or not SLOTS-3 <= end <= SLOTS:
        raise ValueError(f"{key}: unmatched or truncated traces {list(map(len, sequences))}")

    panel = np.empty((HEIGHT, WIDTH, 3), dtype=np.uint8)
    rows = panel.reshape(3, STRIP + CROP, WIDTH, 3)
    headers = rows[:, :STRIP]
    headers[:] = (32, 23, 21)
    for header, name, accent in zip(headers, ["Native 90 FPS", "Sonic 2.0.0", "Vector 3.0.0"],
                                     [(207, 240, 238), (253, 199, 101), (255, 171, 209)]):
        header[:, :6] = accent
        label(header, 18, name, accent, .61)
    timing = "Variable input" if rate == "surge" else f"{rate} FPS input"
    label(headers[0], 246, SCENES[scene])
    label(headers[0], 655, "Same display tick   /   delays retained")
    for strip in headers[1:]:
        label(strip, 246, timing)
        label(strip, 655, "90 Hz target   /   offline Vulkan replay")

    path = dest.with_suffix(".mp4")
    tmp = dest.with_suffix(".part.mp4")
    args = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-f", "rawvideo", "-pixel_format", "bgr24", "-video_size", f"{WIDTH}x{HEIGHT}",
            "-framerate", str(HZ), "-i", "pipe:0", "-an", "-filter_threads", "1",
            "-vf", "scale=out_color_matrix=bt709:out_range=tv,format=yuv420p",
            "-c:v", "libx264", "-threads", "2", "-preset", "veryfast", "-crf", "16",
            "-maxrate", "35500k", "-bufsize", "3200k", "-colorspace", "bt709",
            "-color_trc", "bt709", "-color_primaries", "bt709",
            "-movflags", "+faststart", str(tmp)]
    try:
        with subprocess.Popen(args, stdin=subprocess.PIPE) as encoder:
            for t in range(SLOTS):
                headers[0, :, 1100:] = (32, 23, 21)
                label(headers[0], 1128, f"Tick {t:02d} / 63")
                if t == end:
                    for strip in headers[1:]:
                        strip[:, 645:] = (32, 23, 21)
                        label(strip, 655, "Trace ended   /   last image held for video", (135, 205, 248))
                for row, seq in zip(rows, sequences):
                    # No phase shifts or spatial filtering. A held output after trace
                    # end is editor padding only. It never enters the CSV measurements.
                    rgb = seq[min(t, len(seq)-1), Y:Y+CROP, :, :]
                    cv.cvtColor(rgb, cv.COLOR_RGBA2BGR, dst=row[STRIP:])
                if t in (12, 28):
                    name = f"{dest}-{t}.jpg"
                    if not cv.imwrite(name, panel, [cv.IMWRITE_JPEG_QUALITY, 96]):
                        raise OSError(name)
                encoder.stdin.write(panel.data)
            encoder.stdin.close()
            if encoder.wait() != 0:
                raise RuntimeError(f"ffmpeg failed on {key}")
        tmp.replace(path)
        print(f"VIDEO {path} 90 Hz, {end} measured ticks + {SLOTS-end} marked holds", flush=True)
    finally:
        tmp.unlink(missing_ok=True)


if __name__ == "__main__":
    capture(*sys.argv[1:])
