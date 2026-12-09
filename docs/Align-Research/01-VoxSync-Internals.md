# 01 — VoxSync internals (what the source actually does)

**Upstream inspected:** <https://github.com/liamhiggins2011/voxsync>, `main` @ `cd33bb1f153f317d0299608eff5a10b11ff2db7e`
(2026-12-03, "CI: build the universal macOS release on Intel runners"), parent `af22bd1d69806bef927d15833584ddfd6b780d01`
("VoxSync 0.1.0: vocal alignment plugin (VST3/CLAP) and standalone app"). Tag `v0.1.0`. **The whole history is 2 commits,
one author, created 2026-12-03, 1 star, 0 issues** (GitHub API, queried 2026-12-09). All file references below are to that
revision. Total Rust: 2 790 lines; the engine is `src/dsp.rs` (648 lines) + `src/settings.rs` (133).

Evidence legend used in all docs: **[SRC]** read in source; **[MEAS]** measured by us (doc 08); **[EST]** estimate;
**[WEB]** web source; **[UNVERIFIED]** could not confirm.

## 1. Conventional DSP, no ML — confirmed [SRC]
`Cargo.toml` dependencies: `eframe` (GUI), `cpal` (audio device), `hound` (WAV), `symphonia` (decoders), `rustfft`, `rfd`
(file dialogs), `serde`, `serde_json`, `png`. There is no ONNX/torch/candle/tract/ndarray/model file anywhere in the tree
(`git ls-files` = 22 files, none binary). The alignment engine is hand-written DSP: mel-style spectral features → banded DTW →
WSOLA time-warp → optional YIN+TD-PSOLA pitch → optional envelope level match. This satisfies the "deterministic, no ML,
no Python/cloud/GPU" requirement.

## 2. Pipeline (`dsp::process`, `src/dsp.rs:600`)
Everything is **mono `f32`**; guide and dub must have equal sample rate (`ui.rs` resamples the dub linearly to the guide rate).

| Stage | Code | Algorithm | Notes |
|---|---|---|---|
| Analysis | `analyze` `dsp.rs:29` | Hop = `sr/100` (10 ms). Hann window `next_pow2(0.046·sr)`; 24 triangular mel bands 80 Hz–min(8 kHz, sr/2) on the *magnitude²* of an FFT (via `rustfft`), `ln`, mean-removed (spectral *shape*), ×0.5; plus a 25th feature = frame dB relative to file peak ÷ 8 (floor −6). Frames < peak−50 dB are "silent": feature vector zeroed with loudness −6. Spectral flux kept for onsets. | **Window length depends on sample rate:** 44.1 kHz → 2048 (46 ms); 48 kHz → 4096 (85 ms); 96 kHz → 8192 (85 ms). So features/alignment differ by project rate (fidelity hazard, see doc 12). |
| Pitch track | `yin_track` `dsp.rs:109` | YIN (CMND, threshold 0.15, parabolic interpolation) on a 4× decimated signal made by **box-filter averaging** (poor anti-alias LPF). Range from `PitchRange` (60–850 Hz default). | Only affects timing if `use_pitch_in_alignment` (off by default); always runs (cost, doc 08). Cost O(frames · (dsr/f_min)²). |
| Correspondence | `time_map` `dsp.rs:223` | **Banded DTW** over frames. Local cost = Euclidean distance between 25-D vectors (+ optional octave-folded pitch cost, ≤1). Three moves: diagonal (cost c), guide-advance/dub-hold and dub-advance/guide-hold (cost c·1.3 when `smart_align` and both frames voiced, else c). Band half-width = max(`max_time_shift`·100 = 500 frames (5 s), |nd−ng|+10), capped by `40e6/ng/2`. Direction matrix `u8[ng·width]`, two cost rows. Back-track, average dub index per guide frame. | **Both endpoints forced:** path starts at (0,0) and ends at (ng−1, nd−1) (or the nearest reachable cell). No open-ended/subsequence DTW, no step-slope limits inside the DP, **no confidence/cost report is returned**. |
| "Tightness" | `dsp.rs:337` | Moving average (window `1+0.6·tightness`, +8 if `fewer_edits`) over the *offset* `map[j]−j`. | This is smoothing, **not** a 0–100 % strength. There is no blend between "no correction" and "full correction". We would add `map' = j + s·(map−j)`. |
| Transient protection | `dsp.rs:347` | For each dub spectral-flux onset (`onsets`, `dsp.rs:173`, mean-relative threshold, ≥5 frames apart) force slope 1 for the next 3 guide frames (30 ms). | Crude and off by default (`protect_transients=false`). Guide-frame granularity only. |
| Map sanity | `dsp.rs:359` | Monotonic, slope clamped to [0.25, 4] per frame, inside the dub. | Post-hoc clamp, not part of the search. Slope 4/0.25 is far beyond what WSOLA renders cleanly. |
| Time warp render | `wsola` `dsp.rs:368` | WSOLA: Hann window `next_pow2(0.023·sr)` (1024 @44.1k, **2048 @48k = 43 ms**), hop = n/2, search ±`quality·25·sr/44100` samples (default ±250 ≈ 5.7 ms) in steps of 2 with 4× subsampled un-normalised cross-correlation against the "natural continuation". Position map is linear-interpolated between 10 ms frames. | Pitch is preserved by construction (no resampling). Output length = guide length (the dub is *re-timed onto the guide timeline*). Un-normalised correlation (`dot/√e`) biases toward louder candidates. |
| Pitch edit | `pitch_ratios` `dsp.rs:441`, `psola` `dsp.rs:478` | Per-frame cents correction toward the (smoothed) guide contour, `strength`, `tuning_strength`, `variation`, offset; TD-PSOLA with marks from the YIN track; optional formant shift. | Optional; default off. Re-runs full analysis of the stretched output (`dsp.rs:610-615`). |
| Level edit | `level_gain` `dsp.rs:562` | Attack/decay envelope in dB for guide and dub; gain = (guide−dub)·strength, ±30 dB clamp, smoothed. | Optional; default off. |
| Soft limiter | `dsp.rs:632` | tanh knee above 0.9, **on by default** (`soft_limiting: true`). | Alters peaks even in time-only mode; must not be applied silently in HEAVEN. |
| Stats | `dsp.rs:643` | mean/max |shift| in ms over non-silent guide frames. | The only quality figure; no match-confidence metric. |

### What the correspondence is
Per guide frame j (10 ms), `map[j]` = fractional dub-frame index. It is a monotone piecewise-linear time warp. Syllable-level
"edit points" are not detected explicitly: the warp is the DTW path smoothed by a moving average. Repeats, missing and
extra syllables are absorbed by the DTW horizontal/vertical moves (a "hold" while the other advances), which render as local
stretching/compression up to the 0.25–4 slope clamp. There is no gap/insertion model, no explicit silence handling beyond the
−50 dB-below-peak mask, no breath detector, no confidence gating.

### Complexity [SRC + MEAS]
- Analysis: O(N·W log W) per file, W = FFT size.
- DTW: O(ng · width) time, width = 2·band+1 (≥1001 with defaults) → **1 001 cells/frame**; memory `ng·width` bytes (18 MB for 3 min) [MEAS].
- WSOLA: frames = out_len/(n/2); per frame ≈ (2·tol/2)·(n/4) multiply-adds. Linear in length.
- Measured totals in doc 08 (3 min @ 48 kHz time-only: ≈ 8.0 s on the half-CPU subset ⇒ ≈ 0.044× real time).

## 3. Features VoxSync does not have (vs. the product goal)
| Goal item | VoxSync status [SRC] |
|---|---|
| Stereo/multichannel dub | **No.** Dub is down-mixed to mono and output replicated to all channels (`plugin/src/lib.rs` `process`, `main.iter().map(...).sum()/len`, then `for c in chans { c[i] = out }`). Stereo stack members would be collapsed. |
| Timing strength 0–100 % | No (only smoothing "tightness"). |
| Max local correction | Only the DTW band (`max_time_shift`, seconds) + slope clamp; not a per-edit limit. |
| Match confidence / "never force a match" | **None.** Always returns a path; endpoints forced. |
| Consonant-aware stretch | No. Transient protection is an optional 30 ms slope-1 patch. WSOLA stretches consonants and vowels with the same map. |
| Silence/breath policy | Silent = < peak−50 dB. Breaths above that are treated as speech and warped. |
| Independent timing vs pitch/level | Partly: pitch/level are off by default and pitch-in-alignment is off; but the soft limiter and sample-rate-dependent windows alter results. |
| Lead/Left/Right multiple doubles vs one guide | Each instance runs its own capture+analysis independently (fine, no inter-instance sync needed; costs multiply, doc 08). |

## 4. Capture, transport, playback, persistence, export (`plugin/src/lib.rs`, `src/host.rs`, `src/ui.rs`)
- **Capture:** the plugin captures the main input (dub, mono-mixed) and the sidechain aux (guide) sample-by-sample into `Vec<f32>`s
  inside `HostState` while `armed && transport.playing`. It ends when playback stops or when the host position jumps backwards or
  by > 2 s (loop/seek). Short gaps are zero-filled. `cap_start = pos` becomes `region_start`.
- **Alignment trigger:** the GUI thread (`ui.rs poll_host`, line ~395) picks up the finished capture, writes `guide`/`dub` as 24-bit
  mono WAV to `%APPDATA%/VoxSync/Captures/<millis>-{guide,dub}.wav` (`host.rs capture_dir`, `audio::save_wav`), then
  `start_job` spawns a `std::thread` running `dsp::process` with an `AtomicBool` cancel and `AtomicU32` progress (`ui.rs:228`).
  **Alignment therefore runs on a worker thread, not in `process()`** (good).
- **Playback:** `process()` replaces the buffer samples by `aligned[pos+i−region_start]` blended with the dry via a `Mix` parameter
  (`lib.rs`). No latency is reported (the plugin has none, because it is a pre-rendered cache read at the host timeline index).
  Playback is indexed by `transport.pos_samples().unwrap_or(0)`; it relies entirely on the clip sitting at the timeline position where
  it was captured. **Moving the clip silently breaks it** (no verification against the live input).
- **Persistence:** a `#[persist = "session"]` JSON string (settings, preset name, `guide_path`, `dub_path`, `region_start`).
  The audio itself is *not* in the project: only absolute paths into `%APPDATA%`. Projects moved between machines or after cleaning
  `%APPDATA%` lose the take. `ensure_app` reloads files by path on restore.
- **Export:** `ui.rs export` → `audio::save_wav` (24-bit mono WAV via `hound`, truncating `as i32`, no dither).
- **Import:** `symphonia` (WAV/FLAC/MP3/AIFF/OGG/AAC/ALAC/MP4) → mono mix → linear resample (`audio::resample`, linear interpolation: poor for
  analysis at big rate ratios, acceptable only as a convenience).
- **Capacity:** `st.guide.reserve(sr*60)` at initialize and 300 s on arm; longer captures reallocate **on the audio thread**.

## 5. Independence / reusability map
| Piece | Depends on | Reusable? |
|---|---|---|
| `analyze`, `yin_track`, `onsets`, `time_map` | `rustfft`, `Settings`, std atomics | **Yes** — pure functions over `&[f32]`. Easy to port or wrap. |
| `wsola`, `psola`, `pitch_ratios`, `level_gain` | std only | Yes, but quality-limited (doc 03/04); candidate to replace by Signalsmith Stretch / own WSOLA. |
| `Settings` | `serde` | Yes; but its names ("Tightest Timing", …) should not be copied, see doc 10. |
| `host.rs`, `player.rs`, `ui.rs`, `audio.rs`, `softrender.rs`, `main.rs`, `plugin/` | `cpal`, `eframe`, `rfd`, `symphonia`, `nih_plug`, `png`, `hound` | **No** — GUI/device/plugin framework; do not import. |

## 6. Tests and claimed quality [SRC / UNVERIFIED]
The only test is `voxsync --selftest` (`src/main.rs`), run in CI: it aligns a *synthetic* "demo pair" (`audio::demo_pair`:
harmonic sine voices with two vowel formants, vibrato, noisy consonant bursts) and reports loudness-contour correlation 0.77 → 0.98
(README). There are **no unit tests, no real-voice corpus, no regression thresholds**. The README says "tested in a DAW on real vocal takes"
— **[UNVERIFIED]**; no issues, reports or audio are published. Treat VoxSync as an idea/reference implementation, not a validated engine.

## 7. Provenance caveat (important)
- `src/dsp.rs:1-2`: "Every algorithm here is our own design; the parameter values come from **MECHANICS.md**."
- `src/settings.rs:1,15,…`: "values from the original's preset files", "Default Tightest Timing", "Slightly Loose Timing", "Dub With Gaps –
  Slightly Loose – No Gap Absorb", "High/Low Pitch Dub", parameters "tightness", "smart align", "fewer edits".
- `.gitignore`: `# reverse-engineering notes, kept local` → `MECHANICS.md`, `mechanics.json`.
These strongly suggest the project is a re-implementation guided by reverse-engineering of a commercial product's presets/behaviour
(the names resemble Synchro Arts' VocAlign vocabulary — **[UNVERIFIED]**, we did not compare against that product). The code is
GPL-3.0-or-later as published, but the origin of the *parameter values and naming* is not documented. See doc 10 for the consequence:
do not copy names/presets/UI wording; re-derive and validate parameter choices ourselves.
