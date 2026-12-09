# Align research: integrating VoxSync-style vocal alignment into HEAVEN

Research-only (no code changed). Branch `voxsync-align-research`, cut from `origin/main` `59fac75` (HEAVEN 1.17.0). Upstream studied: `liamhiggins2011/voxsync` @ `cd33bb1f153f317d0299608eff5a10b11ff2db7e`.
Evidence tags: **[SRC]** read in source · **[MEAS]** measured by us (half-CPU wrapper, synthetic audio, cost only) · **[EST]** estimate · **[WEB]** web source · **[UNVERIFIED]**.

**Verdict (doc 13): CONDITIONAL GO — M0–M2 only (offline oracle + C++ engine + quality experiments); NO-GO for plugin integration until experiments E1–E5 pass on real vocals. Recommended approach: B (C++ port, Rust VoxSync as dev-only oracle).**

| Doc | Covers brief item |
|---|---|
| [01 VoxSync internals](01-VoxSync-Internals.md) | 1, provenance |
| [02 Rust FFI integration & API contract](02-Rust-FFI-Integration.md) | 2 |
| [03 Approach comparison A/B/C/D (+ Stretch measurements)](03-Approach-Comparison.md) | 3 |
| [04 Workflow & alignment behaviour, failure cases](04-Workflow-and-Alignment-Behavior.md) | 4 |
| [05 HEAVEN integration](05-HEAVEN-Integration.md) | 5 |
| [06 Capture, timeline, persistence](06-Capture-Timeline-Persistence.md) | 6, 7 |
| [07 UI concepts](07-UI-Concepts.md) | 8 |
| [08 Costs & benchmarks](08-Costs-and-Benchmarks.md) | 9 |
| [09 Real-time safety](09-Realtime-Safety.md) | 10 |
| [10 Licensing](10-Licensing.md) | 11 |
| [11 Validation plan](11-Validation-Plan.md) | 12 |
| [12 Implementation plan & milestones](12-Implementation-Plan.md) | 13 |
| [13 Final verdict](13-Verdict.md) | 14 |
| [Appendix: benchmark harnesses + raw output](Appendix-Benchmark-Harness.md) | reproducibility |

Limits of this research: no real vocals were available, so no alignment-quality claim is made; no GUI/DAW work was done; ARA2/Bitwig and Bitwig state-size facts are from web/forum sources only; licensing notes are not legal advice.
