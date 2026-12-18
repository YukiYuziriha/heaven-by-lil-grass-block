# Harmonics calibration

The Harmonics implementation was calibrated using black-box audio measurements
of a locally installed apulSoft apOpalize instance. Its public control
documentation describes the available processing modes and the intended use of
the harmonic and filter controls. [apOpalize manual](https://apulsoft.ch/opalize/opalize-manual.pdf)

## Measurement procedure

An independent VST3 host rendered stereo cosine tones through both plugins at
48 kHz, with one harmonic soloed at unity and the other orders muted. Each
render lasted two seconds, with a complex Fourier measurement taken over the
last half second. Levels are expressed relative to the input amplitude and
phases are relative to the corresponding input cosine harmonic.

- Band 1 was evaluated at 632.46 Hz with 12-octave and approximately 2-octave
  widths, and at 20 kHz with 12-octave width. H2 was measured from 20 Hz through
  8 kHz, with input peak amplitude 0.2.
- H3–H5 were measured at 80, 500 and 1,000 Hz with the wide 632.46 Hz band.
- Additional measurements varied Dynamics, Drive, Spread and Strength. The
  host recorded the parameter values and their displayed readbacks. Dry H1
  delay was checked separately at 44.1, 48 and 96 kHz.
- Match mode was measured separately at 48 kHz using the same harmonic and
  band isolation.

## Independent DSP model

For complex analytic input `z`, set `m = abs(z)`, Dynamics `D` in [0, 1],
and linear drive gain `g = 10^(DriveDb/20)`. Normalize the analytic signal
using `max(m, 0.001/g^D)`. For harmonic order `h`, its amplitude coefficient
is `min(1, m * (m*g^D)^((h-1)*D))`, applied to the corresponding complex
power of the normalized signal. This reproduces the measured level dependence
and makes Drive inert when Dynamics equals zero.

Strength `S` uses gain `S^(10/(20*log10(2)))`, with 1 at unity and 2 at
+10 dB. For signed per-channel spread `p`, gain is `sqrt(1+p)` on the
attenuated side and `sqrt(1+sqrt(1-(1-p)^2))` on the boosted side. H2 and H5
share a spread direction, with H3 and H4 using the opposite direction.

The passbands use a squared second-order Butterworth response. Its normalized
analog magnitude is `1/(1+x^4)`, where `x=f/high` for low-pass and
`x=(f-low*high/f)/(high-low)` for band-pass. Band-pass normalization accounts
for the original center frequency when an upper edge is clipped. HEAVEN uses
oversampled digital biquads in Minimal mode and a windowed analytic FIR in
Match mode. Minimal mode uses its own quadrature and resampler implementation.

## Results

All errors below are absolute differences between the measured outputs. Cases
where the selected reference harmonic was at or below −60 dBr were excluded
from the aggregate calculations because the quiet tails and numerical floor
can dominate the errors.

| Mode and selected cases | Mean level error | Maximum level error | Mean phase error | Maximum phase error |
|---|---:|---:|---:|---:|
| Minimal, 63 frequency cases | 0.0186 dB | 0.1735 dB | 19.41° | 149.06° |
| Match, 12 wide-band H2–H5 cases | 0.00788 dB | 0.02228 dB | 10.35° | 34.80° |
| Match, all 17 qualifying cases | 0.121 dB | 1.867 dB | 8.57° | 34.80° |

In the 12 additional Minimal control measurements, the maximum harmonic level
error was 0.0015 dB. Minimal latency was five samples, confirmed by the reference
H1 dry phase at 44.1, 48 and 96 kHz. HEAVEN also uses five samples for its
Minimal processing and compensates them in its routing and bypass. Match
declared 1,920 samples for both plugins at 48 kHz, with identical measured H1
dry timing.

Minimal high-frequency absolute phase remains approximate. Match's windowed
FIR has measurable low-frequency errors in filtered cases, especially when
the reference contribution is already heavily attenuated. These measurements
establish close steady-state level behavior within the tested conditions.
They do not certify equivalence on transients, arbitrary multitone material or
subjective listening in a DAW.
