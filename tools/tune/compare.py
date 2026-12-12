"""Run from the Heaven root with the reference DLLs in .cache."""
import ctypes as ct
from pathlib import Path
import sys
import time

import numpy as np
from pedalboard import load_plugin
from scipy.io import wavfile
from scipy.signal import resample_poly, correlate

rate = 48000
cache = Path(".cache")
dll = ct.CDLL(str((cache / "refs.dll").resolve()))
plugin = load_plugin(sys.argv[1])
plugin.mode = "Classic"
plugin.auto_reference = False


def run(name, x, ms):
    if name == "siren":
        plugin.retune_speed_ms = ms
        return plugin(x, rate, buffer_size=128)
    control = dict(fat=max(.02, ms/1000), talent=0, tune=ms)[name]
    y = np.zeros_like(x)
    fn = getattr(dll, name)
    fn.argtypes = [np.ctypeslib.ndpointer(np.float32)]*2 + [ct.c_int, ct.c_float]
    fn.restype = None
    fn(x, y, len(x), control)
    assert np.isfinite(y).all()
    return y


def features(y):
    frames = np.lib.stride_tricks.sliding_window_view(y, 1920)[::480]
    spectrum = np.abs(np.fft.rfft(frames*np.hanning(1920), 4096))
    ac = np.fft.irfft(spectrum**2)[:, :800]
    ac /= ac[:, :1]+1e-12
    peaks = (ac[:, 1:-1] > ac[:, :-2]) & (ac[:, 1:-1] >= ac[:, 2:])
    peaks[:, :55] = False
    i = np.arange(len(ac))
    k = (peaks*ac[:, 1:-1]).argmax(axis=1)+1
    l, m, r = ac[i,k-1], ac[i,k], ac[i,k+1]
    lag = k + .5*(l-r)/(l+r-2*m+1e-12)
    return 1200*np.log2(np.maximum(1, lag)), m, spectrum


def measure(x, ms):
    plugin.retune_speed_ms = ms
    start = time.perf_counter()
    ref = plugin(x, rate, buffer_size=128)
    print("Siren host ms/audio second", round((time.perf_counter()-start)*rate*1000/len(x), 3))
    assert np.array_equal(ref, run("siren", x, ms)), "Reference did not repeat"
    pitch, conf, spec = features(ref)
    voiced = (conf > .45) & (spec.max(axis=1) > spec.max()*.02)
    for name in ["fat", "talent", "tune"]:
        # Autotalent Smooth controls the note boundary, not a time constant.
        if ms and name == "talent":
            continue
        start = time.perf_counter()
        y = run(name, x, ms)
        elapsed = (time.perf_counter()-start)*rate/len(x)*1000
        delay = delays[name]
        y = np.pad(y[delay:], (0, delay))
        f, _, s = features(y)
        error = abs(pitch-f)[voiced]
        delta = np.linalg.norm(s-spec, axis=1)/(np.linalg.norm(spec, axis=1)+1e-9)
        print(name, ms, *np.round([*np.percentile(error,[50,95]), (error>50).mean()*100,
                                   np.median(delta[voiced]), elapsed], 3), flush=True)


noise = np.random.default_rng(42).normal(0, .1, rate).astype("f")
for mode in plugin.parameters["latency_mode"].valid_values:
    plugin.latency_mode = mode
    plugin.reset()
    print(mode, "first block shortfall", len(noise)-len(plugin(noise, rate, buffer_size=128, reset=False)))
plugin.latency_mode = "Mix (lookahead)"
delays = {}
for name in ["fat", "talent", "tune"]:
    delays[name] = int(correlate(run(name, noise, 0), noise).argmax()+1-rate)
print(delays)
takes = []
for track in map(int, sys.argv[2:]):
    sr, samples = wavfile.read(cache / f"zenodo_data/Audio/vocadito_{track}.wav")
    samples = samples.astype("f")
    takes.append(resample_poly(samples[:sr*6], rate, sr)*(.5/np.max(abs(samples))))
    takes.append(np.zeros(rate//2))
audio = np.concatenate(takes).astype("f")
for speed in [0,1,5,10,20,40,80,120,200,300,400]:
    measure(audio, speed)
    print("Siren readback", plugin.retune_speed_ms, flush=True)
