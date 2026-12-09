# Align port: checklist

Goal: C++ port of VoxSync inside HEAVEN whose aligned output is **identical** to the original VoxSync plugin (same input, no other FX). Work on branch `align/*` from `origin/main`; no merge to main until you say so.

## Phase 0: UI decision (current)
- [x] Four placement mockups (A tab, B Stack card, C Routing node, D tab + status dot)
- [x] Independent UI review (consistency, styling, layout, taste)
- [x] Mockups revised with review fixes
- [ ] **You choose a variant** (recommendation: A, with D's status dot on the tab)

## Phase 1: Reference oracle (no plugin change)
- [ ] Build Rust VoxSync as a command-line oracle; render golden WAVs for a fixed test set
- [ ] Record exact parameters and sample-rate handling used by the original plugin
- [ ] Render the same input through the original plugin in a host, to confirm oracle = plugin

## Phase 2: Exact C++ port (offline library)
- [ ] Port analysis (mel features, loudness, silence)
- [ ] Port banded DTW and `time_map` (smoothing, slope clamp, transient protection)
- [ ] Port WSOLA render (and soft limiter)
- [ ] Bit-exactness test against golden WAVs (target: sample-identical; document any float-order difference)
- [ ] Tests: mono/stereo, 44.1/48/96 kHz, silence, short and long takes

## Phase 3: HEAVEN integration
- [ ] Capture via existing sidechain, preallocated, real-time safe
- [ ] Worker thread for analysis; lock-free publish of the result
- [ ] Playback by host position before the graph; no added latency; bypass preserved
- [ ] State save/restore (append-only, tolerant of old state)
- [ ] Align tab per chosen mockup, shared components and tokens, four skins, narrow and wide
- [ ] Verification: Align on + all other FX off, compared against the original plugin

## Phase 4: Release gates (only on your go-ahead)
- [ ] Full tests, benchmarks through `tools/Invoke-HalfCpu.ps1`
- [ ] Version/docs; merge only on your instruction (every merge to main publishes a release)
