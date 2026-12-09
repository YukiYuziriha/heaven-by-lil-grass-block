# 10 — Licensing (research notes, **not legal advice**)

## 1. Facts
| Component | License | Source |
|---|---|---|
| HEAVEN project-owned code | GPLv3 (`LICENSE`); distributed binary is a combined GPLv3/AGPLv3 work because JUCE 8.0.12 is used under its AGPLv3 option | `README.md:111`, `docs/Licensing.md` |
| VoxSync | **GPL-3.0-or-later** (`Cargo.toml` `license`, `LICENSE` = GPLv3 text, GitHub API `GPL-3.0`); README: "The VST3 bindings it's built on are GPLv3, so the plugin has to be as well" | upstream `cd33bb1` |
| `rustfft 6.4.1` and transitive crates (`num-complex`, `num-integer`, `num-traits`, `primal-check`, `strength_reduce`, `transpose`) | all `MIT OR Apache-2.0` | `cargo metadata` on our harness [MEAS] |
| `serde` (only if kept) | `MIT OR Apache-2.0` | same |
| Signalsmith Stretch / Linear | MIT | `ThirdParty/Signalsmith-*.txt`, upstream `LICENSE.txt` @ pinned commit |
| nih-plug / `nih_plug_egui` / egui / cpal / symphonia (VoxSync-only, **not extracted**) | not inspected for the extraction; irrelevant if not imported | — |
| ARA SDK (if ever) | Apache-2.0 [WEB: Celemony/ARA_SDK README, KVR/Rekkerd 2021 coverage]; its JUCE fork is experimental | — |

## 2. Analysis
- **GPL-3.0-or-later code → HEAVEN (GPLv3):** compatible; the combined work stays GPLv3 (+AGPLv3 for JUCE as already declared). Importing/porting VoxSync algorithms (approach B) or linking an extracted Rust crate (A/D) creates a combined/derivative work distributed under GPLv3, which HEAVEN already is. Obligations: keep upstream copyright + licence notices on imported/derived files, mark modifications with dates, provide Corresponding Source for binaries (already done per release, `docs/Licensing.md`), no added restrictions.
- **Static linking** a Rust static library = combined work (same GPL analysis; MIT/Apache deps are GPLv3-compatible; Apache-2.0 is compatible with GPLv3, not GPLv2).
- **Dropping the plugin framework** (nih-plug) removes the VST3-bindings GPL reason but the code remains GPL-3.0-or-later as published: extraction does **not** relicense it. A C++ *re-implementation from the algorithm descriptions* (not copying) could in principle be separately licensed, but since HEAVEN is GPLv3 anyway there's no benefit; port with attribution (derivative) to stay clean.
- **"or later":** HEAVEN's own grant is GPLv3 (README/Licensing.md); combining with GPL-3.0-or-later code is fine. Do not claim the combination is "or later".
- **Source distribution:** HEAVEN's release already ships corresponding source ZIP + installer source (`AGENTS.md`). A/D additionally need vendored crates in that ZIP and `Cargo.lock`.
- **Attribution/notices:** add `ThirdParty/VoxSync.md` (copyright holder per upstream — author handle `liamhiggins2011`, no copyright line appears in the repository files [SRC: the LICENSE is the stock GPL text, no per-file headers] → record author by git metadata and upstream URL), pinned commit `cd33bb1f…`, GPL-3.0-or-later, list of imported/derived functions; README "License & credits" paragraph; Release notes line; source tree: derived files get a header "Derived from VoxSync `dsp.rs` @cd33bb1, GPL-3.0-or-later, modified for HEAVEN". Keep imported code (if any) under `source/src/align/voxsync/` separate from HEAVEN-specific files; a `PROVENANCE.md` records the pinned revision and per-function mapping.

## 3. Provenance risk beyond the licence — requires the user's decision
Upstream states its parameters come from a git-ignored **reverse-engineering** notes file and "the original's preset files" and uses names that appear to mirror a commercial product's presets (doc 01 §7). GPL licensing covers *the code as authored*; it does not clean (a) possible third-party contractual/EULA restrictions on analysing a commercial product, (b) trademarks (product/preset names), (c) possible patents on the commercial alignment method [UNVERIFIED; we did not search patents]. **Recommendation:** (1) treat VoxSync only as an idea source and re-derive parameter values through our own validation; (2) use our own control names and no preset names from upstream; (3) do not copy `Settings` defaults/presets verbatim; (4) if the user wants certainty, ask the author about the origin of the parameter values, and take legal advice before shipping. This is the main non-technical blocker and favours approach B (own implementation informed by, not copied from, upstream).

## 4. Deliverables if implemented
README credit; `ThirdParty/VoxSync.md`; `docs/Licensing.md` section (pin table row); release-notes line; `source/src/align/PROVENANCE.md`; installer source notice; checksums unchanged process.
