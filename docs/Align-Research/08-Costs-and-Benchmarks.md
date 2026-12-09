# 08 — Costs: measured vs estimated; benchmarks still required

## 0. Machine and method
Windows 11, 12 logical processors; **all commands run through `tools/Invoke-HalfCpu.ps1` → 6/12 logical processors, affinity 0x3F** [MEAS]. Single-threaded code, so affinity mainly bounds noise.
Rust 1.97.1 (`cargo`/`rustc`), `--release`, `lto="thin"` (VoxSync's profile minus `strip`); C++: MSVC from VS BuildTools 18, `/O2 /std:c++20`.
Harness = VoxSync `dsp.rs` + `settings.rs` **unmodified** @ `cd33bb1` plus a driver (Appendix, `Appendix-Benchmark-Harness.md`), run in scratch outside the repo, 3 repetitions, median.
**Input is synthetic** (harmonic "singing" with formants/vibrato/noise consonants, dub jittered ±45 ms and ±9 % duration; same generator as upstream's demo). Timings are valid
for cost; they say **nothing** about alignment quality on real voices. Real-voice timing can differ (YIN skips silent frames; DTW cost is content-independent).

## 1. Measured: VoxSync engine, default settings (time alignment only unless noted) [MEAS]
| SR | Length | Syl/s | analyze guide | analyze dub | DTW `time_map` | WSOLA | `process` time-only | `process` +pitch+level | DTW direction matrix | CPU ÷ audio (time-only) |
|---|---|---|---|---|---|---|---|---|---|---|
| 48 k | 10 s | 3 | 49 ms | 49 ms | 17 ms | 56 ms | 216 ms | 287 ms | 1.0 MB | 0.022 |
| 48 k | 30 s | 3 | 201 | 196 | 77 | 226 | 870 | 1 289 | 3.0 MB | 0.029 |
| 48 k | 60 s | 3 | 374 | 366 | 177 | 636 | 2 552 | 3 992 | 6.0 MB | 0.043 |
| 48 k | 180 s | 3 | 1 912 | 1 733 | 618 | 2 099 | 7 957 | 10 545 | 18 MB | 0.044 |
| 44.1 k | 30 s | 3 | 229 | 231 | 136 | 268 | 934 | 1 389 | 3.0 MB | 0.031 |
| 96 k | 30 s | 3 | 859 | 890 | 121 | 1 403 | 4 682 | 5 679 | 3.0 MB | 0.156 |
| 48 k | 30 s | 8 | 337 | 314 | 130 | 356 | 1 565 | 2 144 | 3.0 MB | 0.052 |
| 48 k | 180 s | 8 | 1 572 | 1 510 | 626 | 1 958 | 7 880 | 10 142 | 18 MB | 0.044 |
(`process` includes a 3rd `analyze` of the output for the returned pitch curve — upstream waste; removable ≈ −20 %.) `mean/max shift` printed 18–25 / 40–60 ms: plausible for the synthetic jitter, *not* evidence of correctness.
Observations: linear scaling in length; **96 kHz is ≈ 3.6–5× slower** (8192-point FFT + 8192-sample WSOLA window, `dsp.rs:31,369`) — fix by analysing a decimated 16–24 kHz mono copy (also repairs SR-dependence). Throughput is ≈ 23× real time (3 min in 8 s) on one core.
The 44.1 k DTW row is slower than 48 k despite the same cell count: single-run scheduler/cache noise; repeat in M2 with ≥ 10 reps.

## 2. Measured: Signalsmith Stretch variable-rate render [MEAS] — see doc 03
≈ 1.3 % (default preset) / 0.9 % (cheaper) of one core per mono channel; 180 s in 2.5 s / 1.6 s; latency 60 ms (default).

## 3. Derived/estimated costs [EST — assumptions stated]
| Item | Estimate | Assumption |
|---|---|---|
| Analysis wall time for 10/30/60/180 s @48k stereo dub (mono analysis, render 2 ch) | 0.3 / 1.0 / 3.2 / 9.5 s time-only on this CPU; ≈ 30–40 % less after removing redundant output analysis and decimating analysis | measured rows above + 2nd channel render (+WSOLA ≈ +25 %) |
| Same on a 4-core laptop at ~60 % of this machine | ≈ 1.6× longer (≤ 16 s for 3 min) | scaling guess |
| FFT/DTW matrix | DTW cells = frames × 1 001 = 18 M @3 min; 34 ns/cell [MEAS derived: 618 ms/18 M]; band can be narrowed to ±1 s after a coarse global-lag pass → ~5× fewer cells | `max_time_shift` default 5 s |
| Memory peak per 3-min take @48k stereo dub | capture 3 ch float = 104 MB; job: guide 35 + dub mono 35 + dub stereo copy 69 + output 69 + DTW 18 + features 4 ≈ **230 MB**, resident after finish ≈ **140 MB** (original + aligned stereo) | float32, no compression; **per instance** |
| Playback CPU | < 0.1 % of a core (copy + 5 ms cross-fades, anchor check ≈ one RMS compare per block) | no RT stretch (pre-rendered) |
| Added latency | **0 samples** (doc 05) | |
| Multiple instances (Lead, L, R) | Analysis serialised through one process-wide job queue (bounded by cores, default 1 concurrent): 3 × 9.5 s ≈ 29 s for 3-min takes; memory 3 × 140 MB resident. | static queue is *resource* arbitration, not alignment sync |
| Storage per mono minute (float32) | 44.1 k: 10.6 MB · 48 k: 11.5 MB · 96 k: 23.0 MB; 3 min: 31.8 / 34.6 / 69.1 MB; 24-bit WAV ×0.75; map ≈ 100 fps × ~8 B ≈ 48 KB/min | arithmetic |
| Binary/installer | +0.5–1.5 MB (C++ port); +0.4–1.0 MB (Rust static lib) | harness exe = 1.1 MB [MEAS] |
| Rust build time (only if A/D) | cold 71 s on 6 logical CPUs incl. crate download [MEAS]; cached ≈ 0 | |
| CI changes | B: new test targets only. A/D: install Rust, cache, vendoring, source bundle (`docs/Licensing.md` source package) | |

## 4. Development effort by area [EST, engineer-days; ±40 %]
| Area | B (C++ port) | A/D (Rust FFI) |
|---|---|---|
| Reference-oracle harness (Rust build + golden vectors) | 3 | 1 |
| Engine port/modify (analysis, DTW, confidence, strength, SR independence, stereo render) | 12 | 8 (+ FFI 5) |
| Time-warper (WSOLA port and/or Stretch adapter + consonant handling) | 6 | 3 |
| Capture + playback + anchor check + state | 8 | 8 |
| Worker/job/cancel/publication | 4 | 4 |
| Align tab UI (4 skins, narrow/wide, GUI tests) | 10 | 10 |
| Tests (DSP, state, compatibility, RT-safety) | 8 | 8 |
| Packaging/licensing/docs/release | 3 | 6 |
| Real-material validation + listening iterations | 8 | 8 |
| **Total** | **≈ 62 days** | **≈ 61 days (+ permanent Rust upkeep)** |

## 5. Benchmarks to run before implementation approval (all via `Invoke-HalfCpu.ps1`)
1. **B1 Oracle at scale:** the Rust harness over ≥ 20 real takes (doc 11 corpus), 10 reps, report median/p95 per stage at 44.1/48/96 k.
2. **B2 C++ analysis+DTW prototype** (Signalsmith Linear FFT): parity vs Rust within tolerances (doc 11), same timing table; target ≤ 1.2× Rust.
3. **B3 SR-independent analysis** (decimate to 16/24 kHz mono): timing and alignment-error delta vs native-rate analysis.
4. **B4 DTW band study:** cells/s with band 1/2/5 s, coarse-lag pre-pass, effect on mean error.
5. **B5 Time-warper shootout:** WSOLA vs Stretch (default/cheaper) on the corpus: CPU, artefact metrics (doc 11), listening.
6. **B6 Peak memory** (working-set sampling) for 3-min stereo, plus 3 concurrent instances.
7. **B7 Audio-thread cost** of capture tap + playback + anchor check inside `Processor::render` (extend `EffectsBenchmark.cpp`/`ReleasePerformanceProbe.cpp` pattern): disabled vs enabled, 64/256/1024-sample blocks, 44.1/48/96 k; disabled must be ≈ unchanged.
8. **B8 Hostility test:** analysis running on a worker at normal priority while the audio callback runs: xruns/max block time (jitter) in Bitwig at 64/128-sample buffers.
