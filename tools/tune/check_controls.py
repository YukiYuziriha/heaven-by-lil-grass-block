"""Compare Classic controls on short, repeatable monophonic inputs."""
import sys

import numpy as np
from pedalboard import load_plugin
from scipy.signal import hilbert

from controls import render

p = load_plugin(sys.argv[1])
p.mode = "Classic"
p.retune_speed_ms = 0
p.auto_reference = False


def pitch(x):
    phase = np.unwrap(np.angle(hilbert(x.astype(float))))
    return 1200*np.log2(np.maximum(1, np.gradient(phase)*48000/(2*np.pi))/220)


def tone(cents):
    phase = np.cumsum(2*np.pi*220*2**(cents/1200)/48000)
    return (.3*np.sin(phase)).astype("f")


def compare(x, params, names):
    old = {name: getattr(p, name) for name in names}
    for name, val in names.items():
        setattr(p, name, val)
    ref = p(x, 48000, buffer_size=128)
    for name, val in old.items():
        setattr(p, name, val)
    y = render(x, **params)
    assert np.isfinite(y).all()
    return pitch(ref), pitch(y)


x = tone(np.repeat([10, 20, 30, 40, 65, 90, 130, 160], 12000))
for params, names in [
    ({"amount": 50}, {"amount": 50}),
    ({"amount": 0, "transpose": 2}, {"amount": 0, "transpose_st": 2}),
    ({"reference": 432}, {"reference_a_hz": 432}),
    ({"scale": "major"}, {"scale": "Major"}),
    ({"key": "D", "scale": "minor"}, {"key": "D", "scale": "Minor"}),
    *[({"flex": v}, {"flex": v}) for v in (25, 50, 75, 100)],
]:
    ref, y = compare(x, params, names)
    a, b = [np.median(f.reshape(-1, 12000)[:, 6500:10500], axis=1) for f in (ref, y)]
    assert np.max(np.abs(a-b)) < 1, params
    print(params, "steady cents", np.round(a-b, 1))

t = np.arange(96000)/48000
x = tone(np.where(t < 1, 34, -34))
for h in (0, 50, 100):
    ref, y = compare(x, dict(retune=40, humanize=h), dict(retune_speed_ms=40, humanize=h))
    assert abs(ref[52800]-y[52800]) < 2
    print("Humanize", h, "cents after 100 ms", round(float(ref[52800]), 1), round(float(y[52800]), 1))

x = tone(np.clip((t-1)*10+.5, 0, 1)*100)
for hold in (0, 10, 20, 45):
    ref, y = compare(x, dict(hold=hold), dict(note_hold_c=hold))
    assert abs(int(np.argmax(ref[48000:]>50))-int(np.argmax(y[48000:]>50))) < 3*48
    print("Hold", hold, "switch ms", *[round((int(np.argmax(f[48000:]>50)))/48, 1) for f in (ref, y)])
levels = []
for impact, tail in [(0, 30), (100, 10), (100, 100)]:
    f = pitch(render(x, impact=impact, tail=tail))
    levels.append(np.median(f[50500:51000]))
    print("Impact", impact, "Tail", tail, np.median(f[50500:51000]).round(1))
assert abs(levels[0]-100) < 1 and levels[2] > levels[1]+40
