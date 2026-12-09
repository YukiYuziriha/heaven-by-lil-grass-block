# 13 — Final verdict

## Decision
**CONDITIONAL GO — approve only M0–M2 (oracle, C++ engine, offline quality experiments; ~25 engineer-days [EST], ships nothing user-visible, no plugin behaviour change).
NO-GO on M3+ (plugin integration/UI/release) until experiments E1–E5 pass on real material.**
Rationale: the architecture is sound and low-risk to HEAVEN, but **alignment *quality* on real vocals is entirely unproven** — upstream has no real-voice evidence (doc 01 §6) and our measurements are cost-only on synthetic audio (doc 08).

## What existing source guarantees [SRC]
- Deterministic conventional DSP, no ML, GPL-3.0-or-later, tiny (781 lines), pure functions over mono `f32` (doc 01).
- Alignment runs on a worker thread in VoxSync; cancel/progress via atomics (doc 01 §4).
- HEAVEN already has the pieces for placement: optional Sidechain bus, host playhead sample position, latency reporting, append-only state, Signalsmith Stretch/Linear, bounded-publication patterns (doc 05).
- Cost is modest: 3 min analysed+rendered in ≈ 8 s on one core, ≈ 23× real time [MEAS]; Stretch ≈ 1.3 % CPU per channel [MEAS].

## Feasible with adaptation
Stereo handling (map from mono analysis, same map for each channel); strength 0–100 %, max-correction cap, consonant preservation; SR-independent features; confidence + "do not force" gating; RT-safe capture/playback; hybrid persistence (map + fingerprint + cache); Align tab; WAV export; guide import fallback. None of these exist upstream; all are standard engineering in HEAVEN's architecture.

## Needs experiments (kill criteria in doc 11)
Real-voice accuracy (E1), fast rap/breaths/consonants (E2), WSOLA-vs-Stretch quality (E3), timing independence from pitch/level (E4), SR consistency (E5), anchor verification (E6), persistence healing (E7), Bitwig integration/bounce (E8).

## Cannot be guaranteed
That any automatic alignment will sound natural on fast/ornamented vocals or on different words; that Bitwig keeps a clip anchored when the user moves/warps it (mitigated, not eliminated); ARA2 in Bitwig (no official support found [WEB], unverified); Bitwig state-size limits for embedded audio (unverified); the legal cleanliness of upstream's parameter provenance (doc 10 §3); that a half-day of compute budget estimates hold on weaker machines (estimates only).

## Recommended approach
**B: C++ port inside HEAVEN, Rust VoxSync as dev-only oracle** (doc 03). Pre-rendered aligned clip read by host position **before** the existing graph; capture via the existing sidechain; no new buses, no added latency; hybrid persistence (doc 05, 06, 09).

## Expected quality and workflow gain
For ordinary doubles of the same lyric at moderate tempo: expected to remove most gross timing offsets with a few ms–tens of ms of correction, with the user-controlled strength preserving feel — *plausible, not demonstrated*. Workflow gain: replaces manual comping/nudging of each double (typically minutes per take) by one playback pass + seconds of processing; the biggest win is the zero-routing integration with HEAVEN's own FX. For fast rap or heavily ornamented lines the gain may be small and the tool should refuse rather than force.

## Complexity, resources, maintenance
≈ 62 engineer-days total [EST ±40 %]; RAM ≈ 140–230 MB per instance for 3-min stereo takes; storage per project tiny with hybrid persistence; no installer growth beyond < 1.5 MB; single-toolchain maintenance (HEAVEN-only code). Upstream sync is conceptual only (2-commit single-author repo).

## Major risks (ranked)
1. Quality on real material (E1–E3). 2. Provenance/legal question about upstream's origin (doc 10) — user decision needed. 3. Anchor/clip-move correctness (E6). 4. Real-time safety discipline in `render` (doc 09). 5. Scope creep (pitch/level/ARA/multi-region) — hold as optional.

## Do the benefits justify it?
Yes **if** E1–E3 pass: it removes a repetitive, error-prone chore and fits HEAVEN's double-stacking use. No if real-voice quality is poor; hence the staged GO with cheap, offline, non-shipping first steps and explicit kill criteria.

## Minimum viable scope
Single clip per instance; sidechain capture + guide-file fallback; Strength, Max shift, Natural variation, Consonants; A/B; Clear/Recapture; Export WAV; hybrid persistence; Align tab; no pitch/level match; no ARA; Windows only.
## Future expansion
Pitch/level match (reusing HEAVEN Auto Level), multiple regions, FLAC cache, Linux, ARA2 if Bitwig adopts it, automatable Strength.

## Next action (user)
Answer Q1–Q6 in doc 12 §1, supply a small real-take corpus (and manual alignments if available), and approve M0–M2. Nothing has been implemented, installed or changed in HEAVEN.
