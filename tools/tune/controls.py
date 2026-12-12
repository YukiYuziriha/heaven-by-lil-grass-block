import ctypes as ct
from pathlib import Path

import numpy as np


class Settings(ct.Structure):
    _fields_ = [(name, ct.c_float) for name in
                ("retune", "hold", "amount", "flex", "humanize", "reference", "transpose")]
    _fields_ += [("notes", ct.c_uint), ("impact", ct.c_float), ("tail", ct.c_float)]


KEYS = "C C# D D# E F F# G G# A A# B".split()
SCALES = {"chromatic": range(12), "major": (0, 2, 4, 5, 7, 9, 11),
          "minor": (0, 2, 3, 5, 7, 8, 10), "harmonic-minor": (0, 2, 3, 5, 7, 8, 11)}


def render(audio, retune=0, hold=20, amount=100, flex=0, humanize=0, reference=440,
           transpose=0, key="C", scale="chromatic", impact=0, tail=30):
    mask = sum(1 << ((KEYS.index(key)+i) % 12) for i in SCALES[scale])
    settings = Settings(retune, hold, amount, flex, humanize, reference, transpose,
                        mask, impact, tail)
    dll = ct.CDLL(str(Path(".cache/tune.dll").resolve()))
    fn = dll.tuneWith
    fn.argtypes = [np.ctypeslib.ndpointer(np.float32)]*2 + [ct.c_int, ct.POINTER(Settings)]
    fn.restype = None
    x = np.pad(audio.astype("f"), (0, 480))
    y = np.empty_like(x)
    fn(x, y, len(x), ct.byref(settings))
    return y[480:]
