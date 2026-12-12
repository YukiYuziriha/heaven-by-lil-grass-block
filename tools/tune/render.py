"""Render one mono WAV using the experimental Tune engine."""
import argparse
from controls import KEYS, SCALES, render
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("input", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("milliseconds", type=float)
parser.add_argument("--key", choices=KEYS, default="C")
parser.add_argument("--scale", choices=SCALES, default="chromatic")
ranges = {"hold": (0, 45, 20), "amount": (0, 100, 100), "flex": (0, 100, 0),
          "humanize": (0, 100, 0), "reference": (400, 480, 440), "transpose": (-12, 12, 0),
          "impact": (0, 200, 0), "tail": (3, 200, 30)}
for name, (low, high, default) in ranges.items():
    parser.add_argument("--"+name, type=int if name == "transpose" else float,
                        default=default, help=f"{low} to {high}, default {default}")
args = parser.parse_args()
options = {name: getattr(args, name) for name in ranges}
for name, (low, high, _) in ranges.items():
    if not low <= options[name] <= high:
        parser.error(f"{name} must be between {low} and {high}")
if not 0 <= args.milliseconds <= 400:
    parser.error("Retune must be between 0 and 400 ms")
rate, raw = wavfile.read(args.input)
if raw.ndim != 1 or not raw.size or not np.isfinite(raw).all():
    parser.error("Expected a non-empty mono recording with finite samples")
audio = raw.astype(np.float32)
if raw.dtype.kind == "u":
    audio -= 128
if raw.dtype.kind in "ui":
    audio /= float(2**(raw.dtype.itemsize*8-1))
if rate != 48000:
    audio = resample_poly(audio, 48000, rate)
y = render(audio, args.milliseconds, key=args.key, scale=args.scale, **options)
with args.output.open("xb") as out:
    wavfile.write(out, 48000, y)
