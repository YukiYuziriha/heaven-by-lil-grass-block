"""Render one mono WAV using the experimental Tune engine."""
import argparse
import ctypes as ct
from pathlib import Path

import numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("input", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("milliseconds", type=float)
args = parser.parse_args()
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
dll = ct.CDLL(str(Path(".cache/tune.dll").resolve()))
dll.tune.argtypes = [np.ctypeslib.ndpointer(np.float32)]*2 + [ct.c_int, ct.c_float]
dll.tune.restype = None
x = np.pad(audio, (0, 480))
y = np.empty_like(x)
dll.tune(x, y, len(x), args.milliseconds)
with args.output.open("xb") as out:
    wavfile.write(out, 48000, y[480:])
