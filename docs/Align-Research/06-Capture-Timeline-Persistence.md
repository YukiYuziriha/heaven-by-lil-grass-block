# 06 — Capture, DAW integration, timeline playback and persistence

## 1. Capture options compared
| Option | How | Convenience | Capture time | Cost | Compatibility | Timeline accuracy | Reliability / recall | Verdict |
|---|---|---|---|---|---|---|---|---|
| **A. Sidechain capture in real time** (VoxSync's way) | Arm; play section; record main + aux sample-synchronously with host sample position | Best: no file handling, works on existing clips | = section length (real time) | low | Needs host sidechain routing (Bitwig, Reaper, Cubase, Studio One support aux ins; HEAVEN's CLAP and VST3 layouts already expose it) | **Exact** (same callback, same block) | Good; depends on playing the *whole* section once; loop jumps end capture | **MVP default** |
| **B. Import guide (and optionally dub) as audio file** | File chooser/drag-drop; decode | OK as fallback (no sidechain hosts) | instant | needs decoder (JUCE `AudioFormatManager`, already a JUCE module family) | universal | Needs an explicit offset/anchor chosen by user | Good (file referenced) | **MVP fallback for guide only** |
| **C. ARA2** | Host gives the plugin direct read access to clip audio & positions | Best possible (no playback pass; clip-relative) | none | **High**: ARA SDK (Apache-2.0 [WEB]) + JUCE ARA fork (experimental, Celemony says [WEB]) + per-host quirks; ARA is a *different plug-in role* (document controller/editor view/renderer), not an effect insert | **Bitwig: not supported per available sources** [WEB, forum-level; no official statement found — **UNVERIFIED**, re-check Bitwig release notes before any decision] | exact | n/a | **Not for MVP**; revisit if Bitwig ships ARA2 |
| **D. Offline analysis by host export** (user exports stems) | manual | poor | n/a | none | universal | manual | n/a | document as workaround |

Recommendation: **A + B(guide)**. ARA2 explicitly out of scope; sources for ARA licence/support: ARA SDK README (Celemony/ARA_SDK, Apache-2.0), Celemony JUCE_ARA README, forum threads (see doc 10 refs).

## 2. Capture design (audio-thread safe, see doc 09)
- Pre-allocate a bounded ring/linear buffer **on the message thread at arm time** (`maxCaptureSeconds` default 180 s = 2 × 180 s × 48 kHz × 4 B = 69 MB for guide(mono)+dub(2ch×… see doc 08); refuse longer. VoxSync's unbounded `Vec` growth on the audio thread is *not* copied.
- Record `dub` (up to 2 ch, **raw host main input**, before alignment playback!) and `guide` (mono mix of aux; stereo kept optional) plus `hostSamplePosition` of the first sample and per-block position checks (continuity: gap → zero-fill if < 20 ms else end capture; backwards jump/loop → end capture; this mirrors VoxSync `lib.rs` capture rule with a tighter, explicit constant).
- Capture while Align playback is **forced to passthrough** (otherwise the plugin would record its own aligned output).
- End: set an atomic `captureReady`; the **message/worker thread** (not audio) copies out, hands to the job. 
- Tempo/sample-rate: capture is in samples at the **session sample rate at capture**; store `sampleRate` with the clip.

## 3. Timeline anchoring and playback
Plugin knows only *timeline* sample position (`getTimeInSamples`), **not clip position**. Consequences:
- Playback is `aligned[(pos+i) − captureStart]` for `pos+i ∈ [captureStart, captureStart+len)`; outside → raw input. Moving the clip on the timeline invalidates the anchor.
- **Anchor verification (proposed, E6):** a cheap running check on the audio thread compares the incoming raw dub with the stored original dub at the expected index — block RMS envelope correlation over a ≥ 250 ms window (O(block) with precomputed RMS envelope of the stored dub) — and, if mismatch persists, *fades to raw input and shows "clip moved/changed — recapture or set anchor"*. This is what makes the feature trustworthy; without it a moved/edited clip yields confidently wrong audio. Effort: small; reliability gain: high.
- **Manual nudge:** "Anchor (s)" numeric + "Here" (like VoxSync's *Starts at/Here*) for deliberate relocation, but unnecessary in the normal flow.

| Situation | Behaviour (design) |
|---|---|
| Start mid-region | Index = pos − start; fade-in 5 ms from raw if the check hasn't locked yet. |
| Stop/restart | Pure function of position: no state; guard against NaN/negative position (`unwrap_or`). |
| Loop/seek | Same; at region boundaries cross-fade (≥ 5 ms) aligned↔raw; re-enter correctly. |
| Tempo change | Irrelevant (samples), but host tempo-mapped audio *warping/stretching* of the clip (Bitwig clip warp) changes the incoming dub → anchor check mismatch → fall back. Document: align after final comping/warping. |
| Sample-rate change (project reopened at another rate) | Clip stores its rate; if ≠ current rate → mark stale ("recapture") or resample on the worker (offline, not RT) — MVP: mark stale. |
| Multiple regions on the same track | MVP: **one clip per HEAVEN instance**. Extension: list of clips (anchor, length) ordered, binary search at block start (bounded). |
| Offline bounce / freeze | Same function of position; host usually reports `getTimeInSamples`; test in Bitwig bounce (doc 11). Worker threads must not be needed during render. |
| Playhead absent (`getPosition()` empty or no sample position) | Alignment playback disabled (passthrough), message in UI. |
| Latency/PDC | None added (doc 05). |

## 4. Persistence options
| Option | Pros | Cons |
|---|---|---|
| **Embedded in plugin state** | Travels with the project; no missing files; matches HEAVEN "state restoration" | Size: aligned clip 3 min @48k mono float = 34 MB uncompressed; hosts slow/bloat on save, Bitwig/VST3 state limits unknown [UNVERIFIED]. Compress as 16/24-bit FLAC-like? adds codec. |
| External files (WAV in a project-adjacent or app-data folder, path in state) | Small state; export-friendly; VoxSync's way | **Breaks on moved projects / other machines / cleaned cache** (VoxSync stores absolute `%APPDATA%` paths, doc 01 §4) |
| **Hybrid (recommended):** state stores *only* the **small** things (anchor, sample rate, length, analysis params, **raw alignment map + confidence** ≈ 100 fps × few bytes = ~50 KB per 3 min), plus a **content hash** of the captured original dub and the guide; the heavy audio (captured dub/guide) lives in an external cache keyed by hash (`%APPDATA%/HEAVEN/Align/<hash>.flac|wav`) | Tiny projects; *aligned audio is re-rendered deterministically from original dub + map* (so no need to store aligned audio at all); missing cache → "recapture" or re-import | Needs the original dub: it is *recoverable from the DAW itself* — on next play the live input **is** the original dub (the track audio): so the plugin can rebuild its dub cache by capture-on-playback ("heal" pass), no external file at all, **if** the guide-derived map is kept. |
Key insight: the aligned dub = f(original dub, map). The original dub is always available from the host's playing track; the **map** is the only irreplaceable artefact and is tiny. So: **persist the map (+ metadata + hash fingerprint of the original in state), re-render on load** from a locally re-captured copy of the dub (silent "heal" capture on first play, or the external cache if present). Hash/fingerprint = coarse RMS-envelope signature (not an audio copy).
Caveat: the render needs the *whole* original dub before play passes through it; healing during the first pass means the first pass plays raw. Therefore also keep the external audio cache (best-effort) so reopen on the same machine plays aligned immediately; on a different machine the first pass heals. [EST design; needs E6/E7.]

- **Originals untouched:** captures are copies; nothing is written to the user's audio files. WAV export writes a *new* file only on explicit user action (32-bit float or 24-bit, dithered if 24, mono/stereo as the dub; BWF/iXML timecode = capture start).
- **Missing cache file:** engine state = `needs-heal`; UI shows it; audio = raw input; no crash, no silence.
- **Moving projects between machines:** state has no absolute paths. Cache path derived from hash, not stored.
- **Preset vs project:** alignment data is *not* in factory/user presets (doc 05 §4.4).
- **State format:** append `Align` ValueTree child with `version`; unknown version → ignore (like `FilterMotion` `version==1` check `PluginProcessor.cpp:979`).
