# 12 — Implementation preparation (to start only after explicit approval)

## 1. Decisions required from the user before M1 (open questions)
Q1 Approve **approach B** (C++ port, Rust only as oracle)? · Q2 Max capture length (180 s?) and memory budget · Q3 Should Align enabled-state/aligned data be part of **presets** (recommended: no) · Q4 Include optional pitch/level match in v1 (recommended: no) · Q5 Provenance/legal comfort re: upstream's reverse-engineering origin (doc 10 §3) · Q6 Corpus: user supplies real takes + manual alignments.

## 2. Upstream import
- Revision pinned: `liamhiggins2011/voxsync` @ **`cd33bb1f153f317d0299608eff5a10b11ff2db7e`** (v0.1.0 + CI commit). Re-check `main` before import for drift.
- B: *no source file imported verbatim*; the Rust files `src/dsp.rs` (functions `analyze`, `yin_track`, `onsets`, `time_map`, `wsola`, optionally `pitch_ratios`/`psola`/`level_gain`) are the **reference** and live only in an out-of-tree/dev-tool oracle checkout; HEAVEN keeps `ThirdParty/VoxSync.md` + `source/src/align/PROVENANCE.md`.
- A/D fallback: import exactly `src/dsp.rs`, `src/settings.rs`, `Cargo.lock`-derived crate list in doc 02 §1.

## 3. Directory structure (B)
```
source/src/align/
  AlignTypes.h           POD params/results, versioned state structs
  AlignFeatures.h        framing, mel-band features, onset flux (SR-independent: analyse at 16/24 kHz mono)
  AlignMatch.h           banded/open-ended DTW, cost → confidence, strength/limits/gating, map post-processing
  AlignRender.h          TimeWarper interface; WSOLA impl and/or Stretch adapter (offline, per-channel same map)
  AlignJob.h/.cpp        worker, cancel, progress, results (immutable AlignClip)
  AlignCapture.h         RT capture tap (preallocated), continuity rules
  AlignPlayback.h        RT read of AlignClip by host position, cross-fades, anchor check
  AlignState.h           ValueTree <-> struct, hashing/fingerprint, cache I/O (non-RT)
  AlignExport.h          WAV writer (message thread)
  PROVENANCE.md
source/src/AlignPanel.h  UI (waveforms, curve, controls), shared sizing tokens
source/tests/Align*Tests.cpp, AlignBenchmark.cpp, fixtures/ (small synthetic + user-approved real clips)
tools/align-oracle/      Rust oracle runner + golden-vector generator (dev only; not in release build)
docs/Align-*.md
```
HEAVEN files modified: `PluginProcessor.{h,cpp}` (hook before `engine.process` at the `input[]` construction in `render`, state child, worker owner, parameters appended only if approved), `PluginEditor.{h,cpp}` (`View::align`, tab button/layout slot, persisted view name), `CMakeLists.txt` (test targets, include dir), `README.md`, `docs/Licensing.md`, `ThirdParty/VoxSync.md`. **Not modified:** `VocalEngine.*` (it just sees different input pointers), `Routing.h`, bus layouts, existing parameter IDs.

## 4. Worker/state/cache design — see docs 06 (state/cache) and 09 (threads).

## 5. Backward compatibility
Default OFF; state child `Align` optional; no parameter index changes; bus layout unchanged; golden-render equality with v1.17.0 for all factory presets with Align absent/disabled; tab view persisted value `"align"` unknown to old builds → falls back to `stack` (`PluginEditor.cpp:292` pattern: anything else → stack).

## 6. Branches
`align/m0-oracle` → `align/m1-engine` → `align/m2-offline-proto` → `align/m3-capture-playback` → `align/m4-ui` → `align/m5-persistence-export` → `align/m6-release`, each cut from the previous, merged to `main` **only at M6** (AGENTS.md: every merge to `main` auto-releases). M0–M2 can ship nothing user-visible (tests/tools only → "tooling-only changes" path, no plugin rebuild per AGENTS.md).

## 7. Rollback
Feature flag at CMake level `VOCALSTACK_ENABLE_ALIGN` (default ON only at M6) and runtime flag; removal = delete `align/` + hook lines; state child ignored by older builds; revert is a single branch revert. Alignment cache files are disposable.

## 8. Milestones
| # | Deliverable | Depends | Complexity | Acceptance | Blockers |
|---|---|---|---|---|---|
| **M0** | Oracle: Rust VoxSync build + golden vectors + corpus harness; E1 result on real takes | Q5, Q6, corpus | S | E1 report; kill/continue decision | corpus availability |
| **M1** | C++ features+DTW parity with oracle (offline, no plugin) | M0 | M | parity §4 doc 11 passes; B2 timing ≤ 1.2× | none |
| **M2** | Strength/limits/confidence/open-ended/SR-independence + time-warper shootout (E2–E5, B3–B5) | M1 | M–L | metrics pass; listening on corpus approved by user | quality of consonant handling |
| **M3** | RT capture + playback + anchor check + job queue in `Processor` behind runtime flag; no UI | M2 | L | RT-safety tests, B7, B8, E6; disabled = bit-identical | host position availability |
| **M4** | Align tab UI (4 skins, narrow/wide, 2nd-monitor GUI test) | M3 | M–L | GUI tests, screenshots, no focus theft | none |
| **M5** | Persistence (map+hash+cache heal), WAV export, guide-file import | M3 | M | E7, recall/bounce tests | Bitwig state-size limits (UNVERIFIED) |
| **M6** | Docs/licensing/credits/release; live Bitwig listening sign-off | M4,M5 | S–M | doc 11 full matrix, user listening pass | user availability |
Mandatory: M0–M5 minus UI polish; Optional: pitch/level match, multi-region clips, ARA, Linux build, FLAC cache, automation of Strength.

## 9. Test fixtures
Synthetic pairs (generator from the harness) for determinism/parity only; ground-truth warped real clips (user-approved, short); L/R stack triplets; silence/NaN/denormal/extreme-length edge clips; state blobs from v1.17.0 (compat).

## 10. Release/build changes (B)
New test targets in CMake (`vocalstack_align_*`), benchmark target; no new dependency (Signalsmith Linear already pinned); installer unchanged; docs updated; per AGENTS.md rebuild affected binaries, run tests via HalfCpu, refresh `Windows-x64` binaries and version only at M6 release.
