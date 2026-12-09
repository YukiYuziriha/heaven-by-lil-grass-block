# 04 — Workflow and alignment behaviour (proposed), failure analysis

Source facts: doc 01. Everything about *proposed* behaviour is design [EST/UNVERIFIED] until experiments in doc 11 run.

## 1. Simplified workflow (target: 4 user actions)
1. Insert HEAVEN on the double track; route the lead/guide to HEAVEN's existing **Sidechain** input (host side; unchanged HEAVEN bus layout).
2. Align tab → **Arm & Capture**; play the section (HEAVEN records dub + guide in lock-step while the transport runs).
3. On stop, alignment runs automatically on a worker thread (progress bar; never blocks audio/UI) and the aligned double starts playing at its original timeline position, with **Strength** at a conservative default (e.g. 70 %).
4. Adjust Strength / Max shift / Preserve; A/B Original↔Aligned; optional **Export aligned WAV**. Everything downstream is the existing HEAVEN graph.
Simplifications vs VoxSync: no "Hear:" source menu or guide monitoring by default (guide is analysis-only); no region "Starts at/Here" (position is *the capture position*, see doc 06); no preset zoo — 3 controls + 2 advanced; auto re-align on parameter change only for cheap post-map stages (strength/smoothing act on the stored raw path, no re-analysis, <10 ms).

## 2. Controls and what each does (all timing controls independent of pitch/level)
| Control | Meaning | Implementation basis |
|---|---|---|
| **Timing strength** 0–100 % | `map' = j + s·(map−j)` applied to the stored raw correspondence; 0 % = untouched original, 100 % = full DTW path. Applied after confidence gating. Cheap, re-render only. | New (VoxSync has none, doc 01 §3). |
| **Max local correction** (ms) | Per-frame cap on |map'−j| change *rate* and absolute offset change within a phrase; e.g. 80 ms default. Keeps natural differences between takes. | New; VoxSync only has band + slope clamp. |
| **Keep natural variation** (smoothness) | Smoothing window on the offset (VoxSync `tightness`, `dsp.rs:337`); long window = fewer, gentler edits. | Re-use idea. |
| **Preserve consonants/transients** 0–100 % | Slope forced to 1 around detected onsets (VoxSync `protect_transients`, `dsp.rs:347`, but crude: 30 ms on guide frames); we'd use the dub onset list, a configurable window, and *absorb* the stretch in the following sustained vowel. | Re-design. |
| **Pitch match** (off by default) | Optional PSOLA/cents correction (`pitch_ratios`/`psola`). Off in MVP. Never affects the timing map unless the advanced "use pitch in matching" flag is on. | Optional later. |
| **Level match** (off by default) | Optional envelope gain (`level_gain`). Off in MVP; HEAVEN already has Auto Level/Volume Match (see `docs/Auto-Level-Plan.md`) — prefer those. | Skip in MVP. |
| **A/B** | Original vs Aligned; implemented as a click-free crossfade (≥5 ms) between two pre-built read paths, not a DSP change elsewhere. | New. |

Timing independence: the map is computed on spectral-shape + loudness features (pitch cost term OFF by default, `use_pitch_in_alignment=false`, `dsp.rs:239`). Level changes do
not change the mean-removed spectral shape but *do* change the 25th loudness feature (relative to file peak) — a quiet double vs a loud guide is normalised by "dB relative to each file's own peak". So level is largely, not perfectly, decoupled; **E4** measures this.

## 3. Effect of the strength setting
Because `map'` is linear in `s`, local stretch ratio = `1 + s·(r−1)` where `r` is the full-correction local ratio. Strength therefore also scales artefact severity
linearly (rate 4× → 1.75× at 25 %). Combined with the max-correction cap this gives bounded artefacts; the UI must show the *resulting* max ratio.

## 4. Failure cases and the policy (never force a questionable match)
Upstream behaviour is the DTW path with forced endpoints and no rejection (doc 01). Proposed engine additions: (a) open-ended start/end (allow leading/trailing dub or guide to be unmatched), (b) per-frame local cost → confidence (normalised distance vs. both files' median voiced cost), (c) segments below `min_confidence` or with |slope| beyond limits are **frozen to slope 1 (identity offset held)** with a visible "not corrected" marker, (d) global gate: if the fraction of low-confidence voiced frames > X % (default 35 %), the result is flagged "not aligned — takes differ too much" and Aligned stays disabled (A/B defaults to Original).

| Case | Predicted behaviour with *upstream* code [SRC reasoning] | Proposed handling |
|---|---|---|
| Different words / lyrics | DTW still returns a path, warps arbitrarily within ±5 s band. | Low confidence → rejected; message. |
| Missing syllable in dub | Horizontal DTW move: guide advances, dub holds → a stretched fragment (up to slope 4) — audible smear. | Confidence gate + max-shift cap; hold identity over the gap. |
| Extra/repeated syllable | Vertical move: dub advances, guide holds → fast-forward/compression. | Same. |
| Very fast rap | 10 ms frame / 46–85 ms window smears syllables at ≥8 syl/s; transitions blur; WSOLA window 23–43 ms ≈ a syllable. Synthetic test at 8 syl/s ran with a 40–50 ms max shift [MEAS, synthetic only]. | Smaller feature window (SR-independent ~25 ms), higher min-confidence, short max shift; list as "needs experiment E2". |
| Different melodies | Spectral-shape features carry vowel identity, mostly pitch-independent; pitch cost off → mostly unaffected. Cases where harmonic structure dominates mel shape (high pitch, sparse harmonics) degrade. | Experiment E4. |
| Whisper/shout/processed | Mel-shape differences + loudness feature (peak-relative) dominate cost; reverb/FX smear spectra. | Allow aligning from the *dry* tap only; show confidence. |
| Long pauses | Both "silent" (peak−50 dB) → feature = constant; DTW free to slide anywhere inside; offset noise during silence. | Pin offset (interpolate) across silence; don't stretch silence unless leading/trailing. |
| Breaths | > peak−50 dB → treated as speech; may be matched to consonants/fricatives. | Breath/fricative class (high-band energy without voicing) given lower weight; experiment E2. |
| Noise/bleed | Raises floor so silence threshold (relative to peak) misclassifies; spectral shape of noise matches itself → spurious alignment of noise. | Noise-floor estimate; confidence gating. |
| Big offsets (> 5 s) | Outside default band → forced wrong; band auto-widens only by length *difference*. | Coarse global lag estimate first (cross-correlation of loudness envelopes) then banded DTW; refuse if > limit. |
| Different lengths | Forced end anchors: trailing content compressed/expanded to end at the same point. | Open-ended DTW; capture is bounded by the user's play range so mismatch is rare. |
| Intentional rhythmic variation (swing, push/pull) | Strength 100 % erases it. | Strength < 100 %, max-correction cap, smoothness. |

## 5. Detecting and communicating artefacts
Per-frame stretch ratio, confidence and "not corrected" spans are drawn in the Align tab (doc 07). Readouts: mean/max shift (ms), % frames corrected, max stretch ratio, #rejected segments, "risk" flag (max ratio > 1.5 or > N consecutive frames at the clamp). Automated sanity metrics in doc 11 (cross-correlation improvement of onset-envelope vs guide; stretch-ratio histogram).
