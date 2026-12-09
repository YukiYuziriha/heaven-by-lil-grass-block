# 05 — Integration with HEAVEN (from current source, v1.17.0 `59fac75`)

All references: `source/src/…` at `origin/main` `59fac75` ("Release HEAVEN 1.17.0 with keytracking"), read in this worktree.

## 1. Facts about the host architecture [SRC]
- **Buses** (`PluginProcessor.cpp:113`): main input "Vocal In" stereo (enabled), **optional input "Sidechain" stereo** (disabled by default), output "Stack Out" stereo. `isBusesLayoutSupported` (`:505`) = 2 input buses, 1 output, mono/stereo allowed on each.
- **CLAP** layouts are patched into the clap-juce wrapper (`cmake/PatchClapSidechain.cmake`): 9 port configs, legacy IDs 0–2 preserved, aux mono/stereo appended.
- **Audio path** (`Processor::render`, `:656`): reads the playhead (`getPlayHead()->getPosition()`: bpm, ppq, `getTimeInSamples()`, `getIsPlaying()`), builds `input[2]` from the main bus, `donor[2]` from the aux bus, then `engine.process(input, output, count, settings, hostBypass, donor, auxiliaryChannels, …)` in spans (MIDI events, modulation ticks, ≤ 32-sample filter-motion spans).
- **Input handling** (`VocalEngine.cpp:660-690`): samples are metered, optionally levelled, pushed into `dryDelay` and read back `latencySamples` later as the "latency-aligned dry"; `globalMix` blends this dry against the full graph (`:893-898`); `hostBypass` produces the latency-aligned dry.
- **Latency** (`prepareToPlay` `:546`): `setLatencySamples(engine.latency())` = `vocalLatency()+routingReserve` (default 1344 samples, `VocalEngine.h:66`); may only change at host activation (`PluginProcessor.cpp:533-545` comment).
- **State:** `getStateInformation` → `copyState()` (`:893`) = APVTS ValueTree + `Modulation`, `FilterMotion`, routing graph children → XML → `copyXmlToBinary`. `restoreState` (`:970`) rejects wrong root tag (`"VocalStack"`), tolerates missing children with defaults. Presets are XML of the same state (`PresetManager.h`, `pasteSettings` `:1357`).
- **UI views:** `enum class View { stack, routing, fxOnly }` (`PluginEditor.h:65`), buttons `stackTab/routingTab/fxOnlyTab` (`PluginEditor.cpp:263-272`), view persisted in the layout property by name (`:292`, `:676`).
- **Undo:** the APVTS has no UndoManager (`parameters(*this, nullptr, …)` `:117`); rack undo exists in editor tests (`RackUndoIntegrationTests.h`).
- **Existing sidechain semantics:** *Sidechain Blend* (Lead↔host sidechain crossfade) and the Spectral Morph *donor* both consume the aux bus (`docs/Getting-Started.md:142-199`, `docs/Sidechain-SpectralMorph-Integration.md`).

## 2. Placement decision
**Aligned dub replaces the *main input* before the graph** — i.e. between `mainInput` read and `engine.process` in `Processor::render`: `input[]` points to an "alignment playback" buffer (when enabled & valid & region active) instead of the host's main-bus buffer. Everything downstream (dry delay, Lead, generated voices, Stack/Routing/FX Only graph, global mix, bypass, metering of *input*) then sees the aligned dub. This matches the requested signal flow:

```
host main in ─┐                         ┌─ Align OFF/no valid clip/outside region → raw main in
              ├─► AlignmentPlayback ────┤
host aux in ──┘ (analysis only)         └─ Align ON & inside region           → aligned dub (pre-rendered, indexed by host sample position)
                       │
                       ▼
               existing engine.process (unchanged)  ─► Stack Out
```
Consequences:
- **Bypass/global mix dry** = aligned dub (by design: the "original" *within HEAVEN* is the aligned take). A/B Original↔Aligned is the Align tab's own switch before the graph. State this in docs.
- **Metering "input"** would show the aligned signal; add a note (input meter measures post-alignment). Optional: tap raw input for the meter.
- **Latency:** none added. The cache is read at `hostPosition + i`; the engine then delays by its existing latency and the host PDC compensates exactly as for live input. **Do not** add latency to "look ahead": the aligned data is already computed.
- Because the aligned clip is *non-causal* relative to live input, no look-ahead buffer is needed; the extra work is a bounded copy loop.

## 3. Sidechain: share, do not add buses
- **Share the existing optional Sidechain bus** for capture. Adding a bus or changing `BusesProperties` changes host-visible layouts and can break existing projects/automation (AGENTS.md: "Preserve … bus layouts"). **Do not** add buses.
- **Conflict analysis:** during *capture* the aux carries the lead/guide. If the user also uses Sidechain Blend / Spectral Morph donor at that time they get the lead as donor — harmless but musically odd; Align reads aux **read-only**, never routes it to output. After capture the aux may carry a different signal; *alignment playback does not read aux at all*, so there is no ongoing conflict (guide audio is not needed for playback).
- **Hosts without sidechain** (HEAVEN supports a disabled aux): **Import guide file** path (doc 06), so the Align tab works with `getChannelCountOfBus(true,1)==0`.
- Each instance has the aux routed independently by the host; multiple doubles (Lead, L, R) each capture the same guide in their own instance: no inter-instance communication (requirement met by construction).

## 4. Invariants that must hold (existing behaviour unchanged when disabled)
1. Align **default OFF**; with no valid clip the `input[]` pointers are exactly the main-bus pointers → bit-identical output (test: golden render vs 1.17.0 over all factory presets, `FactoryPresetAudioTests.cpp`, `BaselineCompatibilityTests.cpp` style).
2. Opening/closing the Align tab changes only editor state (`View::align` added to `View`; persisted layout property gets "align"; default stays "stack"). No parameter/DSP change.
3. Alignment *enabled* state is a processor state flag (independent of tab visibility), stored in state XML child `Align` (missing → disabled).
4. No new host-visible parameters in the MVP except **optionally** appended automatable `Align Strength` and `Align On` (append-only parameter indices per AGENTS.md; legacy states get defaults). Preset load must **not** carry captured audio or the on/off flag by default (alignment data belongs to the project, not to a sound preset); decide with the user (open question Q3, doc 12).
5. Offline bounce/transport restarts: playback is a pure function of `(clip, hostSamplePosition)`; no wall-clock state.
6. Automation/modulation: modulation targets stay as-is; `Align Strength` (if host-visible) may be an automation target but not a modulation target (compare existing rule at `PluginProcessor.cpp:2066`).
7. Undo/redo: Align actions (capture, clear, strength) are state changes with `withNonParameterStateChanged`; no APVTS UndoManager exists, so Align defines its own Clear/Recapture confirmation instead of undo (MVP).

## 5. Files to touch (MVP) — see doc 12 for the full list
`PluginProcessor.{h,cpp}` (capture tap, playback selection, state child, worker owner), `PluginEditor.{h,cpp}` (+View::align, tab button, layout), new `AlignEngine.h`, `AlignCapture.h`, `AlignPlayback.h`, `AlignPanel.h`, `CMakeLists.txt` (tests), `docs/`, `README.md`/`Licensing.md`/`ThirdParty/` (credit).
