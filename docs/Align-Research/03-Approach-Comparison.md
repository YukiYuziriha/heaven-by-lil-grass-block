# 03 — Integration approaches compared (A / B / C / D) and recommendation

Facts used: VoxSync engine = 781 lines of Rust over `rustfft` (doc 01); HEAVEN already links **Signalsmith Stretch** (`source/CMakeLists.txt`,
commit `88061fd4…`, MIT) and **Signalsmith Linear** (`7bb1c8f3…`, MIT, which provides FFT/STFT); build is CMake+MSVC, static CRT; releases are produced per merge to `main` (`AGENTS.md`).

## Signalsmith Stretch as a time-warper — measured [MEAS]
Harness: C++20, MSVC (VS BuildTools 18) `/O2`, pinned Signalsmith commits, mono 48 kHz, 512-sample output blocks, input consumed at a continuously varying
rate 0.75–1.25× (`process(in, n_in, out, 512)` with `n_in` changing every block) = the "variable-rate" use needed here. Half-CPU subset.

| Preset | Audio | Time | RTF (CPU/real-time) | Worst 512-block | `inputLatency/outputLatency` |
|---|---|---|---|---|---|
| default (120 ms block, 30 ms interval) | 10 s | 129 ms | 0.0129 | 1.84 ms | 2880 / 2880 samples (60 ms) |
| default | 30 s | 399 ms | 0.0133 | 3.20 ms | same |
| default | 180 s | 2 509 ms | 0.0139 | 18.9 ms (one outlier; scheduler) | same |
| cheaper (100 ms / 40 ms) | 180 s | 1 607 ms | 0.0089 | 2.1 ms | 2400 / 4320 |

Conclusions: (i) Stretch handles a per-block changing rate (the supported `process(inputSamples ≠ outputSamples)` form,
`signalsmith-stretch.h:210`), (ii) one mono channel costs ≈ 1.3 % of one core in real time — a pre-rendered cache is therefore *not* needed for CPU
reasons, but (iii) block-time outliers (18.9 ms) and the `tmpProcessBuffer.resize` in `process` (`:218`) make an audio-thread stretcher unattractive, and
(iv) it adds 60 ms of internal latency unless the render is done offline and indexed (as proposed). Quality on speech with a *rapidly* varying rate is **untested** (experiment E3, doc 11); phase-vocoder
smearing of consonants is a known weakness, WSOLA a known strength at small ratios.

## Per-approach assessment
### A — Rust static lib + custom C FFI (engine + WSOLA/PSOLA from VoxSync)
- **Advantages:** least code to write for the first prototype (extract 2 files, ~1–2 weeks to FFI); algorithm fidelity to upstream = exact (same code), upstream bug-fixes trivially diffable.
- **Disadvantages:** second language/toolchain in every build and release; CRT/link/vendoring issues (doc 02); upstream is a 2-commit, single-author project, so "upstream sync" is mostly hypothetical; we must modify the engine anyway (stereo, confidence, SR-independence, strength) so fidelity to upstream *disappears quickly* and we become maintainers of a Rust fork.
- **Complexity:** low–medium (FFI) but permanent build tax. **Performance:** [MEAS] 8 s for a 3-min take. **Regression risk:** build/release pipeline (high impact: blocks releases). **Fit:** poor (HEAVEN is single-toolchain C++/JUCE). **Windows/Linux:** both work with Rust toolchain.
### B — Port to C++ (and reuse Stretch / own WSOLA)
- **Advantages:** one toolchain; engine becomes ordinary HEAVEN DSP code under existing test/benchmark/HalfCpu workflow; native stereo/confidence/SR-independent design from day 1 (we are changing the algorithm anyway); can use Signalsmith Linear FFT already in the tree; no vendoring, no CRT issue.
- **Disadvantages:** re-implementation effort ≈ the same ~800 lines (analysis 80, YIN 60, DTW 120, WSOLA 60 + new confidence/strength/transient logic); porting bugs; fidelity must be proven against a reference (use the Rust build as *golden oracle*, doc 11).
- **Complexity:** medium (≈ 2–3 weeks for engine incl. oracle tests [EST]). **Performance:** equal or better than Rust (same algorithms; FFT via Signalsmith Linear SIMD) [EST]. **Regression risk:** low (new isolated header; no change to existing DSP). **Maintenance:** HEAVEN-only. **Upstream sync:** manual, cherry-pick ideas; pin the upstream revision in `ThirdParty/` for attribution. **Linux/Windows:** identical.
### C — Host VoxSync's CLAP/VST3 inside HEAVEN
- Rejected on source facts: the plugin is mono-only (`lib.rs`), has its own egui GUI (an embedded second UI toolkit/window inside a JUCE editor), uses a global `%APPDATA%` capture directory and `try_lock` on the audio thread (doc 09), reports no latency and exposes no map/confidence. Hosting a plugin inside a plugin also needs a CLAP/VST3 hosting layer and nests host transport/sidechain routing that HEAVEN cannot satisfy simply. **Fidelity high, control zero.** No go.
### D — Hybrid: Rust analysis + C++ stretch/capture/playback
- Keeps the Rust-toolchain tax of A but not the benefit (the Rust part is the only ~250 lines that matter: `analyze`+`time_map`), and the FFI surface carries features, maps, confidence. Worth it **only if** the team wants Rust long term. Rejected: the Rust-only part is smaller than the integration glue.

| Criterion | A | B | C | D |
|---|---|---|---|---|
| Time to first working prototype | **fastest** | medium | slow, fragile | medium |
| Single toolchain/CI | no | **yes** | no | no |
| Stereo, confidence, SR-independent (needed) | rewrite in Rust | **native** | impossible | rewrite in Rust |
| Algorithm fidelity to VoxSync | exact | oracle-tested | exact | exact |
| Upstream sync | easy but low value | manual | n/a | easy but low value |
| Release-pipeline risk | high | **low** | high | high |
| Windows / Linux | ok / ok | **ok / ok** | ok / hosting hard | ok / ok |
| Dev effort (engine → plugin-ready) | ~4–6 wk | ~5–7 wk | >8 wk, unlikely | ~5–7 wk |

## Recommendation
**Approach B (C++ port) with the Rust VoxSync build kept strictly as an out-of-tree *reference oracle* (dev machines only, not in the release build, not in the plugin).**
Reasoning from source: the useful part of VoxSync is ~250 lines (analysis + banded DTW) over FFT; everything the user cares about (stereo,
strength, "never force a match", consonant preservation, repeatable across sample rates, safe real-time playback) is **missing upstream** and must be written regardless;
the plugin-side code of VoxSync (capture/playback/persistence/threading) is not reusable (doc 09). Writing that in C++ inside HEAVEN's architecture costs less than carrying a Rust build in a release pipeline that publishes on every merge.
Use Stretch **or** a ported WSOLA behind one `TimeWarper` interface; pick by experiment E3 (doc 11); default expectation: WSOLA-class for speech at ratios within ±25 %, Stretch as fallback for larger ratios.
Fallback if B's port fails parity (E1/E2): approach D with the Rust analysis vendored.
