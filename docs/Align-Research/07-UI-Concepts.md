# 07 — Align tab: UI concepts

Visual language: HEAVEN's shared geometry (Neon reference), 4 skins, shared Mix slider/knob sizing tokens, tab buttons `Stack | Routing | FX Only | Align` (`PluginEditor.cpp:263-272`, positions `:460-462` need one more slot). AGENTS.md rules to respect: no keyboard-focus theft (Space must reach the DAW), skin-only colour differences, text fits at narrow/wide sizes.

## Layout (conceptual, wide)
```
┌ HEAVEN  [Stack][Routing][FX Only][Align]                         theme · reset · copy · paste ┐
│  ┌ GUIDE (sidechain)  ───────────────────────────── waveform, voiced/silence shading ───────┐ │
│  ├ ORIGINAL (dub)     ───────────────────────────── waveform ─────────────────────────────┤ │
│  ├ ALIGNED (dub)      ───────────────────────────── waveform (same time axis) ────────────┤ │
│  └ OVERLAY: guide ▒ over aligned ▓ (toggle)   +   correction curve: offset (ms) vs time,   ┘ │
│    frames "not corrected" hatched; stretch-ratio ribbon below; click = audition position      │
│  [● Arm & Capture]  Source: ◉ Sidechain  ○ Guide file…   Anchor: 1:23.45 s  ▶ A/B: [Original|Aligned]│
│  Strength ━━━━●━━ 70%   Max shift ━●━━ 80 ms   Natural variation ━━●━ 50%   Consonants ━━●━ 60%   │
│  [Advanced ▾ pitch/level match (off) · min confidence · smoothing]                                │
│  Status: "Aligned. mean 22 ms · max 61 ms · 3 spans not corrected"     [Clear] [Recapture] [Export WAV…]│
└──────────────────────────────────────────────────────────────────────────────────────────────┘
Narrow: waveforms stack, the correction curve moves under ALIGNED, controls wrap to two rows.
```
- **Capture controls:** one button with explicit state (Idle / Armed—press play / Capturing 00:12 / Aligning 63 % / Ready). Progress is the engine's phase+fraction (doc 02 `job_progress`).
- **Timeline placement info:** absolute capture start/length and "clip anchor verified ✔ / mismatch ✖" from the anchor check (doc 06).
- **Artefact communication:** hatched "not corrected" spans, red tick where stretch ratio > 1.5, readout of max ratio; tooltips explain.
- **A/B:** Original/Aligned switch; keyboard-free (clicks must not claim focus).
- **Clear/Recapture:** two-step confirmation (no undo in HEAVEN's state model).
- **Export:** system file dialog on the message thread; never in the audio path.

## Keep vs redesign of VoxSync UX (`src/ui.rs`, 1 084 lines of egui)
Keep: the lane concept (guide/dub/aligned lanes + curves), progress bar, status line with mean/max shift, "Capture" arming flow, Export aligned. Redesign: remove "Hear:" monitor menu (guide mix-in), "Starts at/Here" as primary control, preset menu with VocAlign-like names (doc 10), egui entirely (HEAVEN is JUCE; no second UI toolkit). Waveforms/curves rendered from message-thread snapshots (min/max peak arrays), like existing `…Bridge.h` snapshot patterns (`SpectralMorphBridge.h`).

## Verification (when built)
All four skins × narrow/wide; GUI testing on non-primary monitor per AGENTS.md (enumerate displays first); distinguish offscreen snapshot from physical-monitor tests. Not done in this research (no UI built).
