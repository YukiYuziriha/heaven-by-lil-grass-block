# Tune comparison lab

This is an experimental mono renderer. HEAVEN's rack and packaged plug-ins
are unchanged. The independent C++ engine uses a decimated normalized
difference detector, a chromatic target with relaxing hysteresis, smoothed
resampling speed, cubic interpolation and period-length splices. By default it uses
A440, one singer, full correction and no formant preservation.

## Run

From the repository root in an x64 MSVC developer shell with Python 3.11,
NumPy and SciPy installed, run the following in PowerShell.

```powershell
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 cmd.exe /c tools\tune\build.cmd
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 python tools/tune/render.py dry.wav tuned.wav 0
```

The last argument is Retune in ms from 0 to 400. Output is a new float WAV
at 48 kHz with the nominal 480-sample delay removed. Tests cover impulse
delay, silence/reset, a detuned sustained sine, independent instances,
automation and irregular chunks at 44.1, 48, 96 and 192 kHz.

For comparison only, install Pedalboard 0.9.26 and prepare these local
dependencies under the ignored .cache directory.

- Clone [x42](https://github.com/x42/fat1.lv2/tree/96b3da42673b8bb270e49acc6727ee7f9d53a20d) at that revision into fat.
- Extract [Autotalent 0.2](https://deb.debian.org/debian/pool/main/a/autotalent/autotalent_0.2.orig.tar.gz)
  and [FFTW](https://www.fftw.org/pub/fftw/fftw-3.3.5-dll64.zip) here.
  The adapters compile the upstream DSP directly for local evaluation.
  Keep these dependencies and the combined research DLL out of releases.
- Extract zenodo_data/Audio from [Vocadito v2 by Bittner et al.](https://zenodo.org/records/5578259).
  Keep recordings and renders local. Respect the dataset terms.
- Supply the actual Windows VST3 module inside the installed Siren bundle.

```powershell
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 cmd.exe /c tools\tune\build.cmd compare
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 python tools/tune/compare.py "C:\Program Files\Common Files\VST3\Siren.vst3\Contents\x86_64-win\Siren.vst3" 7 10 11 12 13
```

## Initial results at 2a3b6d6

Siren 1.1.9 Classic, Mix lookahead, chromatic, Auto Reference off, default
20-cent hold. First six seconds per take with 500 ms separators. Development
tracks 1, 2, 4, 5 and 6. Separate singers S6–S10 on tracks 7, 10, 11, 12 and
13 produced the table. Siren rendered twice identically at each setting.
Requested 40 and 200 ms read back as 40.1 and 200.3 ms.

| Requested ms | Tune median cents | Tune p95 cents | Tune frames over 50 cents | x42 median cents |
|---:|---:|---:|---:|---:|
|0|2.32|62.15|5.96%|7.27|
|1|2.22|60.85|6.08%|7.19|
|5|2.28|53.27|5.38%|5.60|
|10|2.47|43.58|4.07%|3.57|
|20|2.77|35.84|3.01%|3.46|
|40|3.03|31.35|1.44%|5.43|
|80|2.98|25.62|0.92%|10.77|
|120|2.85|22.03|1.09%|14.23|
|200|2.52|19.98|1.01%|18.17|
|300|2.13|19.13|1.01%|21.06|
|400|2.00|18.42|0.92%|22.88|

At 0 ms x42 achieved 47.9 cents p95 and 4.69% over 50 cents. Autotalent
at minimum Smooth gave roughly 9 cents median and 13% over 50 cents,
varying slightly between runs. Its Smooth shapes note boundaries, so only
the hard endpoint was compared. x42 uses 0.2 bias and its 20 ms minimum
filter for all faster settings. Its correction resets on target changes.
These are specific configurations, not an exhaustive preset search.

The script estimates periods by autocorrelation over 40 ms Hann windows
every 10 ms after noise-based delay compensation. It pools frames with
reference correlation above 0.45 and spectral peak above 2% of maximum.
Printed columns after engine and ms are median and p95 absolute pitch
difference, percentage over 50 cents, median relative magnitude-spectrum
L2 difference, and elapsed ms per audio second. Tracking errors, transitions
and residual timing differences can affect all scores. No blind listening
test yet. On full track 7 the relative waveform residual was 1.10 at hard
and 0.82 at 400 ms. Phase and splice timing remain unresolved.

Tune took typically 2.4 ms per audio second here with a 10 ms nominal delay.
This is offline throughput. The VST host includes different overhead and
buffering. Its first unflushed call returned 380, 1889 and 76 fewer samples
in Track, Mix and Live respectively at 48 kHz. Verify in Bitwig before
drawing conclusions about monitoring latency or callback deadlines.

## What informed the initial implementation

Targeted local decompilation suggested a median comparison with a six
semitone threshold and octave folding. Type recovery warnings and unknown
path activation make this tentative. It did not establish Siren's real-time
shifter. No vendor implementation was imported. A 36-cent sharp to 36-cent
flat step around A3 supported exponential Classic correction. A rising
100-cent sweep over 800 ms switched near 50 cents with hold disabled and
55 cents with 20-cent hold. The relaxing margin is our approximation.
Natural behaved differently and is outside this comparison.

## Classic controls and transition update

Use the renderer options below with any mono WAV. Controls are exposed in
the offline tool only. Retune is still the third positional argument in ms.

```powershell
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 python tools/tune/render.py dry.wav lead.wav 20 --key D --scale minor --amount 90 --flex 25 --humanize 50
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 python tools/tune/render.py dry.wav push.wav 0 --impact 80 --tail 55
```

- Key accepts C through B with sharps. Scale accepts chromatic, major,
  minor and harmonic-minor. The DSP can also take a 12-bit pitch mask.
- Amount (0–100%) scales correction in semitones. Transpose (±12 semitones)
  acts independently on voiced audio. Reference sets A4 from 400 to 480 Hz.
- Hold (0–45 cents) resists note switching. Flex (0–100%) leaves more of the
  pitch movement near note boundaries. Humanize (0–100%) increases the
  Retune time on sustained notes and has no effect at 0 ms.
- Impact (0–200 cents) pushes past the new target in the direction of a note
  change. Tail (3–200 ms) is its exponential time constant. These are original
  controls. Impact defaults to zero. Amount, Flex and Retune also affect the
  added motion. They do not model a specific Siren preset.

Targeted decompilation and inspection of vector instructions indicated a
pitch history and semitone-domain correction. Some routines were only
partially recovered. The implementation uses measured behavior. A low-level
stereo noise probe on a 36-cent sharp A3 indicated two read positions one
period apart, a wrap near 24 samples of advance at 48 kHz, and roughly
linear weights over 96 samples. Tune now uses that asymmetric travel, a
2 ms splice shortened for large shifts and a one-hop speed ramp.
The absolute phase, onset decisions and unvoiced behavior still differ.

Run check_controls.py with the same Siren module path as compare.py.
It checks steady offsets, Flex, D minor, C major, reference tuning, transpose,
Humanize at 40 ms, a 100 ms chromatic slide and accent decay. These synthetic
tests sample the parameter ranges. Natural mode, formants, tracking controls
and generated vibrato remain outside this renderer.

Run transients.py with the Siren module path followed by one or more local
Tune DLL paths. Against the 2a3b6d6 build, on the two five-take sets above,
the relative errors at hard tune changed as follows. Lower is closer.

| Measure | Tracks 1,2,4,5,6 | Tracks 7,10,11,12,13 |
|---|---:|---:|
|20 ms window magnitude spectrum|0.155 → 0.149|0.126 → 0.107|
|Positive spectral flux|0.417 → 0.407|0.333 → 0.285|
|Energy above 4 kHz|0.048 → 0.040|0.123 → 0.066|
|Waveform residual|1.333 → 1.310|1.145 → 1.092|

Both sets have now been used for development. These are descriptive
measurements and cannot establish perceptual equivalence.

On the second set, Tune median pitch differences at 0, 20 and 400 ms
fell to 1.83, 2.38 and 1.83 cents. At 0 ms the 95th percentile was 54.79
cents and 5.39% of frames exceeded 50 cents. Typical offline processing
cost was about 2.7 ms per audio second with the same 10 ms nominal delay.

## Interactive Tune preview

The preview runs the C++ DSP through WebAssembly. Open the generated
.cache/HEAVEN-Tune.html directly in Chrome. It embeds the engine, fonts and
font licenses. No server, network or DAW is needed. The built-in phrase is
synthetic. Open audio decodes a file locally and auditions up to the first
12 seconds of the first channel at 48 kHz. Parameter changes rerender the
loop. The browser does not model real-time host latency.

- Pitch History opens by default and overlays estimated input and fully wet pitch, independent of Mix.
  It shows the tuned note and pitch difference in cents.
- Accent Shape maps the vertical axis to Impact and horizontal axis to Tail.
  The curve illustrates the accent decay before the other tuning controls.
- Click a scale note to toggle it, then Restore scale to undo custom edits.
  Drag vertically on knobs and values, horizontally on sliders. Ctrl adjusts
  in finer steps. Double-click to restore a control's starting value.
- The demo opens in D minor. Switching views preserves settings and playback.
  Hard, Smooth and Push change character settings only.

The direct note editing and Ctrl gesture draw on
[x42 Auto Tune](https://www.x42-plugins.com/x42/x42-autotune).
[Flayr Tune](https://github.com/FlayrLabs/flayr-tune) informed the note
readout and pitch display. These are independently built layouts.

From the repo root, with Zig 0.13.0 on PATH, Python, the native test DLL
from the build above, Playwright and Chrome installed, run the following.

```powershell
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 cmd.exe /c tools\tune\preview.cmd
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 python tools/tune/pack.py
pwsh -NoProfile -File tools/Invoke-HalfCpu.ps1 python -B tools/tune/check_preview.py
```

The check runs offscreen. To save PNGs of both Neon views as pitch.png and
accent.png in .cache, add --capture to the last command.
