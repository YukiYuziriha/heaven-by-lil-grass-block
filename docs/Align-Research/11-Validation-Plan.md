# 11 — Validation methodology (nothing here has been run; synthetic audio and compilation are never evidence of quality)

## 1. Material corpus (to collect/record with the user's permission; no copyrighted commercial stems in the repo)
Slow ballad, melodic mid-tempo, fast rap (≥ 8 syl/s), double-time rap, aggressive/shout, quiet/whisper, natural doubles of the same singer, L/R stacks (Lead + L + R), deliberately offset takes (±50/±200/±1000 ms), consonant-heavy lines (s/t/k/ch), different pronunciation/ad-libs, **bilingual English/Russian** lines (different phoneme inventories: palatalised consonants, vowel reduction), breaths, noisy room, processed/reverbed guide. 20–30 pairs, 10–60 s each; ground truth for part of it: **manual alignment by the user** and *synthetic ground-truth sets* made by time-warping a real take with a known warp (valid for timing error only).

## 2. Systems compared
Original (no alignment) · standalone VoxSync release `v0.1.0` (Windows zip) · VoxSync `cd33bb1` built by us (oracle) · HEAVEN-integrated prototype · manual alignment by the user · commercial tools **only where lawfully available** to the user (licence/trial owned by the user; we do not bundle or reverse-engineer them).

## 3. Objective metrics
| Metric | How | Pass target (to be fixed with the user before M2) |
|---|---|---|
| Timing error vs ground truth (synthetic warps) | per-frame |map−truth|, median/p95 | median ≤ 10 ms, p95 ≤ 30 ms at strength 100 % |
| Onset/syllable alignment | onset detector on aligned vs guide; match within ±20 ms; precision/recall | recall ≥ 85 % (real doubles) |
| Pitch preservation (pitch correction **off**) | YIN contour of aligned vs original over voiced frames; mean |Δ cents| | ≤ 10 cents mean, p95 ≤ 25 |
| Level preservation | RMS envelope delta | ≤ 0.5 dB mean |
| Artefacts | stretch-ratio histogram; fraction of frames with ratio > 1.5; transient energy-preservation ratio around dub onsets; spectral-flux anomalies vs original | thresholds from listening |
| Stereo | inter-channel correlation/phase before vs after on L/R pairs | unchanged within 0.05 |
| Naturalness | blind ABX + MUSHRA-style with ≥ 3 listeners incl. the user | not significantly worse than manual |
| Speed/memory | doc 08 benchmarks | within doc 08 budgets |
| Repeatability | run twice, bit-identical map and audio (same binary, same threads) | exact |
| Offline-render accuracy | Bitwig bounce vs real-time play of the same region | sample-identical (bit-exact where host allows) |
| Recall | save/close/reopen project → aligned playback identical | identical to pre-save |
| Stability | 8 h soak with transport start/stop/loop/seek; 1 000 capture/clear cycles; no leaks, no xruns | none |

## 4. Parity vs original VoxSync (approach B oracle test)
Port must reproduce the oracle: same inputs, same parameters, fixed SR (44.1 k): **map RMS difference ≤ 1 frame (10 ms) and ≥ 98 % of frames within 1 frame**, aligned-audio correlation ≥ 0.99 (before our intentional changes). Then each intentional deviation (SR independence, open ends, confidence, strength) is a named, separately-tested change with before/after metrics.

## 5. Experiments that gate GO (each has a kill criterion)
| ID | Question | Method | Kill if |
|---|---|---|---|
| E1 | Does upstream's alignment work on **real** voices at all? | Run Rust oracle on 10 real pairs; user-judged + metrics | median error > 30 ms or audible artefacts on > 50 % of takes |
| E2 | Fast rap / breaths / consonants | Corpus subset; confidence gating prototype | no gating setting avoids audible smear while keeping > 60 % of improvements |
| E3 | Time-warper choice (WSOLA vs Stretch) at ratios 0.75–1.35 | B5 listening + metrics | neither acceptable for speech consonants |
| E4 | Timing independent of pitch/level | pitch-shifted/level-changed copies of the same take align to same map (±1 frame) | > 3 frames drift |
| E5 | SR independence | same material at 44.1/48/96 k map consistency | > 1 frame disagreement after the decimated-analysis fix |
| E6 | Anchor verification false-pos/neg | moved/edited/identical clips in Bitwig | false negatives (plays wrong audio) > 0 in 100 trials |
| E7 | Hybrid persistence "heal" | save/reopen/move project between machines | map invalid or wrong clip applied |
| E8 | Bitwig integration | capture via sidechain, play/loop/seek/bounce, 64/128-sample buffers | any xrun attributable to Align |

## 6. Live Bitwig requirements
Real DAW session, user-supplied vocals; non-primary monitor for GUI work (AGENTS.md); **never terminate Bitwig / overwrite a loaded plugin** — user closes the host for installs; test in sandbox + non-sandbox plugin hosting modes; document Bitwig build tested. Distinguish automated from listening tests in every report.
