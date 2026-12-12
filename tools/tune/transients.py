"""Compare Tune DLLs against a local Siren Classic render, 48 kHz mono."""
import ctypes as ct
from pathlib import Path
import sys

import numpy as np
from pedalboard import load_plugin
from scipy.io import wavfile
from scipy.signal import resample_poly

rate = 48000
cache = Path(".cache")
plugin = load_plugin(sys.argv[1])
plugin.mode = "Classic"
plugin.auto_reference = False
plugin.retune_speed_ms = 0


def render(path, x):
    dll = ct.CDLL(str(Path(path).resolve()))
    fn = dll.tune
    fn.argtypes = [np.ctypeslib.ndpointer(np.float32)]*2 + [ct.c_int, ct.c_float]
    fn.restype = None
    padded = np.pad(x, (0, 480))
    y = np.empty_like(padded)
    fn(padded, y, len(y), 0)
    return y[480:]


def features(x):
    frames = np.lib.stride_tricks.sliding_window_view(x, 960)[::120]
    s = np.abs(np.fft.rfft(frames*np.hanning(960)))
    # Absolute positive spectral change and upper-band energy.
    flux = np.linalg.norm(np.maximum(0, np.diff(s, axis=0)), axis=1)
    high = np.linalg.norm(s[:, 80:], axis=1)
    return s, flux, high


def score(a, b):
    return np.linalg.norm(a-b)/np.linalg.norm(a)


def evaluate(tracks):
    takes = []
    for track in tracks:
        sr, raw = wavfile.read(cache / f"zenodo_data/Audio/vocadito_{track}.wav")
        x = raw.astype("f")
        takes.append(resample_poly(x[:sr*6], rate, sr)*(.5/np.max(abs(x))))
        takes.append(np.zeros(rate//2))
    x = np.concatenate(takes).astype("f")
    ref = plugin(x, rate, buffer_size=128)
    a = features(ref)
    for path in sys.argv[2:]:
        y = render(path, x)
        b = features(y)
        print(tracks[0], path, *np.round([score(u, v) for u, v in zip(a, b)] +
                                        [score(ref, y)], 5), flush=True)


evaluate([1, 2, 4, 5, 6])
evaluate([7, 10, 11, 12, 13])
