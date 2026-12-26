# HEAVEN by lil grass block

**The plugin might have critical bugs leading to severe performance losses.**

**Build a vocal stack. Split it into parallel effects. Or run just the delay.**

HEAVEN is an open-source audio effect for **Windows x64 · CLAP and VST3**. Turn one take into **up to eight generated voices plus an independent Lead**, shape each branch, and bring it all back together in a modular effects graph. Stack, Align, Routing and FX Only are four views of the same patch. The editor reopens in the last selected view. Each view remembers its own window size: Stack and FX Only resize vertically, and Align and Routing can resize both ways without going smaller than Stack.

[Download the latest release](https://github.com/YukiYuziriha/heaven-by-lil-grass-block/releases/latest) · [Included FX](#included-fx) · [Routing](#routing-in-neon) · [Install](#download--install) · [First patch](#first-patch)

## Pitch engine

In **Settings → Pitch Engine**, select **Spectral** for the original spectral shifting or **Low Latency** for the more CPU-efficient variable-delay engine. The mode applies to pitch processing on the Lead, generated voices, independently shaped Sidechain and recorded voices. Both modes use the same host-reported vocal latency to keep parallel paths and bypass aligned when switching live. The selection is saved per instance, and older sessions open in Spectral.

## Align and separate vocal outputs

Drop recordings onto up to eight voice lanes, choose a **REF** lane and align the other takes to it. Compare **Original / Aligned**, then drag a WAV back to your DAW or route voices to separate outputs.

![Neon Align view with three recorded voice lanes, Voice 1 set as the reference, an aligned recording on Voice 2, and its clip detail open below the arranger](docs/showcase/align-arranger.png)

[Align workflow and shortcuts](docs/Getting-Started.md#align-recorded-voices)

The ARA-capable VST3 build exposes the same Align workspace in a compatible host. Assigned host regions appear automatically across the shared ARA document. Select REF and use the existing Align tools, with Manual mode available separately. [ARA workflow and supported scope](docs/ARA-Align.md)

## Included FX

### Tune

**Tune a lead vocal or turn sharp note changes into an effect.** Add Tune to the Stack FX rack or put one on each solo vocal in Routing before combining voices. Stereo channels share one pitch detector. Start with **Hard** for fast correction, **Smooth** for a gentler pull or **Push** for an exaggerated snap. Choose a key and scale or tap individual notes to build a custom scale.

![Tune’s Pitch History in Neon, with a wrapping sweep cursor, scale rows and separate detected and estimated tuned pitch traces](docs/showcase/tune-pitch-history.png)

**Retune** sets the glide from 0 to 400 ms. **Note Hold** sets how far pitch crosses a note boundary before switching. **Flex** softens correction for pitches farther from target, and **Humanize** eases the glide on held notes. In **Accent Shape**, drag up to increase the pitch kick with **Impact**, then right to extend its decay with **Tail**. **Pitch History** sweeps across the selected scale and shows the detected input and estimated tuned pitch before Mix.

Tune adds **10 ms of processing delay** per serial stage at standard sample rates from 44.1 to 192 kHz. Five parallel instances add 10 ms to the longest path. Five in series add 50 ms. Other processing and the audio interface can add delay.

| Category | Effects |
| --- | --- |
| Tone & filters | [3D EQ](#3d-eq), EQ8, XP Filter, Synth Filter — all with [Keytrack & Envelope](#keytrack--envelope) |
| Dynamics & utility | Compressor, Gate, Auto Level, Gain, Stereo |
| Color & motion | [Harmonics](#harmonics), Waveshaper, Saturator, Bitcrusher, Chorale |
| Space & time | Delay, Reverb, Convolution, [Granular](#granular), Vocal Glitch |
| Spectral & multiband | Spectral Morph, [Multiband](#multiband) |

In **Synth Filter → Comb**, drag the graph horizontally to set the fundamental and vertically to set signed **Feedback** from −95% to +95%. Resonance and Drive are inactive in Comb.

### Harmonics

**Add controlled second- through fifth-order harmonics to the part of a sound that needs more color.** Add Harmonics from **+ FX** or place it on an individual branch in Routing. H1 Dry controls the original audio inside the effect, while H2–H5 set the added harmonic levels. Use the individual Solo switches to hear selected harmonic orders in isolation. Dynamics and Drive shape level-dependent harmonic generation, Spread distributes harmonic orders in stereo, and Strength adjusts their combined level up to 200%.

Four parallel input filters select what generates harmonics. Band 1 starts enabled and uses low-pass when its lower edge reaches 20 Hz or Pitch Track is enabled. It passes the full range when both edges reach the frequency limits. Bands 2–4 are band-pass filters and start off. Each has Frequency, Bandwidth and Gain. The frequency graph edits source nodes directly and displays estimated added H2-H5 power in colored strips above the neutral input silhouette. Use the numbered switches to enable sources, drag their nodes to set frequency and gain, and drag the selected source edges or use Alt-wheel for bandwidth. Enable **Track fundamental** and drag the two vertical search boundaries to constrain pitch detection between 50 and 1200 Hz. The manual frequency remains the fallback when the search yields no qualified pitch. Mix crossfades between the latency-aligned original signal and the effect output. Five vertical harmonic level faders sit alongside four horizontal shaping sliders. Compact windows offer Levels and Shaping pages while keeping the graph visible.

Harmonics adds five samples of routing latency in its default mode. Enable **Match** for phase-aligned processing with **40 ms** of total latency per serial stage. HEAVEN requests a latency update when switching modes and the host applies it. [Harmonics control guide](docs/Getting-Started.md#harmonics).

### Multiband

**Compress the low end, saturate the mids, and widen the highs—in one Multiband.** Split into two or three bands, then give each band its own FX chain. In **Stack** or **FX Only**, add Multiband with **+ FX** and switch between its **Low / Mid / High** tabs. The tabs edit the same effects and wiring you see in Routing. If a custom patch can’t be represented as serial band chains, edit it in Routing. Switching to two bands from the rack keeps the Mid chain for later.

![Wide Routing view with LFOs modulating both crossover sliders and three live band spectra; the Low, Mid and High outputs feed a Compressor, Saturator and Stereo effect respectively](docs/showcase/multiband-routing.gif)

- **Zero latency by default:** the Linkwitz–Riley crossover gives you **24, 48, or 96 dB/oct**. With no band FX, the bands sum to a flat magnitude response, but the phase differs from dry.
- **Optional Linear Phase:** pick **Wide, Medium, or Narrow** transitions. It adds **512 samples** (about **10.7 ms at 48 kHz**); untouched bands recombine to dry after delay alignment. HEAVEN requests a latency update when switching modes; the host applies it.
- **See and move the split:** orange and purple lines mark the cutoffs, with real-time spectra from each band before its FX. Drag **Shift both crossovers** to move both cutoffs by the same frequency ratio; the handle recenters without undoing the move.

### 3D EQ

**Frequency and gain are just the first two dimensions.** Give any of the eight bands its own **Depth**: leave a surgical cut at 0% for direct EQ only, then push a different band back for a spatial effect. The live input spectrum runs beneath the band curves, so you can see where your signal sits as you shape it.

![HEAVEN’s 3D EQ in the Main Bus FX rack, with the band controls and an interactive spatial response plot](docs/showcase/3d-eq.png)

Drag the diamonds to shape your bands, middle-drag to orbit the plot, or switch to **Top** or **Front** when you want a flat view. Add **3D EQ** in the Main Bus FX rack, or drop it anywhere in your Routing patch and open the graph in a resizable window from the Routing inspector.

*The curves show each band’s settled direct EQ response, not the spatial return or live dynamics. The expanded Routing plot can briefly glitch while dragging the node ([issue #1](https://github.com/YukiYuziriha/heaven-by-lil-grass-block/issues/1)).*

### Keytrack & Envelope

**Play your filters and EQ shapes with MIDI notes.** In **Stack** or **FX Only**, select XP Filter, Synth Filter, EQ8, or 3D EQ and open **Keytrack / Envelope**. The tab changes the controls without hiding the effect graph. The original response stays visible; a second solid curve shows the tracked response when it differs. XP Filter and Synth Filter also mark the tracked cutoff with a diamond.

![3D EQ with the eight band buttons beneath the plot, Keytrack below them, and a live envelope release to the right](docs/showcase/3d-eq-keytrack-envelope.png)

Available in [HEAVEN v1.17.0](https://github.com/YukiYuziriha/heaven-by-lil-grass-block/releases/tag/v1.17.0) and later.

- **Keytrack:** MIDI is the default source. **Audio Pitch** can follow the incoming audio when no MIDI note is held. **Note Offset** transposes the tracked target by up to ±36 semitones, **Tracking** sets how far the shape follows the pitch, and **Manual Shift** moves it independently. At 100% and zero offset, the standalone filters follow the played fundamental; the EQs use MIDI note 48 as their neutral reference.
- **EQ scope:** **Full** shifts all EQ bands together; **Per Band** lets each band have its own tracking settings. The envelope has its own **Global / Per Band** switch, independent of how pitch tracking is scoped.
- **Envelope:** Use **Attack, Hold, Decay, Sustain, and Release** with a signed **Amount** to sweep the frequency up or down. The graph shows the live envelope stage and shift. The envelope is off by default.

**Bitwig + Serum 2:** If HEAVEN shows **No MIDI received** after Serum 2, put **Note Transpose** at **0 semitones** before Serum 2 and a **Note Receiver** between Serum 2 and HEAVEN. Set the receiver’s **Note Source** to **Note Transpose**, not Serum 2, so it taps the original notes before the synth. An [alternative reported on Xfer’s forum](https://xferrecords.com/forums/general/serum-2-no-midi-thru-option) is to put Serum 2 in an **Instrument Layer** and leave HEAVEN immediately after the layer, outside it.

### Granular

**Turn the last phrase into a pitched stereo texture without losing the original take.** Granular continuously captures recent audio. Set **Lookback** to reach farther into the recording, tune **Pitch**, and play with **Grain length** and **Grain density** to go from distinct repeats to a continuous layer. **Stereo spread** and **Timing scatter** loosen the pattern. **Reverse** flips individual grains, while **Freeze** holds the captured audio and lets grains keep playing.

![Granular selected in Routing while LFOs animate the grain-length, density and lookback guide as the plugin processes generated audio](docs/showcase/granular-routing.gif)

Try routing **Granular Wet Out → Delay → Reverb → Granular Wet Return** to echo the grains without echoing the dry vocal. Use **Mix** to blend the whole wet path back in. The animated grain envelopes are a guide to the settings, not a live waveform.

**Other highlights:** Auto Level targets sustained RMS without lookahead. Spectral Morph blends a **DONOR** into **MAIN** in Magnitude or Envelope mode, with donor Freeze and an optional raw host sidechain. Vocal Glitch fires MIDI-triggerable reverses and ratchets.

## Routing in Neon

![Neon Routing at 100% Motion: Lead through Granular to Output, with a separate Delay and Reverb wet path](docs/showcase/neon-routing.gif)

*Neon Routing with visual motion set to 100%.*

Build per-voice or main-bus chains, branch into parallel FX, or patch effects into a **wet pocket** without sending the dry signal through them. Drag a disconnected node over a cable: an accent outline means it can splice in; red means the drop won’t change the wiring. One Undo restores the cable and node position. Resize expanded cards from their bottom-right grip, and use **Fit** to bring the whole patch into view. [Patch your first wet path](docs/Getting-Started.md#shape-only-the-wet-signal).

## Grass Block theme

![Grass Block Stack at 100% Motion, with pixel-style controls, voice cards and moving meters](docs/showcase/grass-block-stack.gif)

Grass Block gives Stack pixel lettering and blocky textures without changing how the patch sounds. Use **Skin** to cycle between Device, Neon, Spectral and Grass Block. New instances start in Neon; saved patches retain their skin.

[Browse earlier effect demos and capture notes](docs/showcase/README.md).

## What you can make

- **Doubles and layered harmonies.** Shape pitch, fine detune, formant, gain, pan, delay and motion per generated voice, with independent Lead edits. Start clean or pick from [30 factory presets](docs/Factory-Presets.md).
- **Recorded doubles.** [Blend a host sidechain into the Lead](docs/Getting-Started.md#blend-a-recorded-double-with-sidechain), raw or shaped independently with the Sidechain card.
- **Evolving patches.** Use LFO or Random modulation on supported controls and save the whole patch as a preset.

## Download & install

Download **`HEAVEN-…-Windows-x64-Setup.exe`** from the [latest GitHub release](https://github.com/YukiYuziriha/heaven-by-lil-grass-block/releases/latest). Close your DAW, then run Setup and choose **CLAP**, **VST3**, or both. Setup installs for the current Windows user without admin access. It does not replace copies installed for all users. You can uninstall it from **Settings → Apps → Installed apps**.

The installer is unsigned, so Windows may show a SmartScreen warning. The release includes **SHA-256 checksums**, **corresponding source**, and a **Windows x64 ZIP** for manual installation. To install manually, extract the ZIP and copy the format your host supports:

| Format | What to copy | Install location |
| --- | --- | --- |
| CLAP | `HEAVEN by lil grass block.clap` | `%LOCALAPPDATA%\Programs\Common\CLAP\` or `C:\Program Files\Common Files\CLAP\` |
| VST3 | The **entire** `HEAVEN by lil grass block.vst3` folder, including `Contents` | `%LOCALAPPDATA%\Programs\Common\VST3\` or `C:\Program Files\Common Files\VST3\` |

Close hosts that have HEAVEN loaded before replacing it. Add the install location to your host’s scan paths if needed, rescan, and insert **HEAVEN by lil grass block** as an audio effect. Keep the included license files, source notice, font licenses and third-party notices with your copy. No macOS, Linux or standalone binaries are supplied.

## First patch

1. Insert HEAVEN on a vocal track. For generated doubles, turn on **DOUBLE**, dial in **Human** and **Width**, then balance Lead against the voices with **Lead / Stack**. Leave DOUBLE off to suspend generated voices; Lead and Sidechain still work.
2. Click any voice tab or **Expand Voices** to open the full row. Each voice switch remembers its setting independently of DOUBLE.
3. Use **+ FX** for main-bus effects. Open **FX Only** to work on just that rack, or open **Routing** to build per-voice, multiband or sidechain paths.
4. Set the header **MIX** slider to blend the original input with the whole patch, trim **Output**, and save a preset.

[Getting Started](docs/Getting-Started.md) · [Build from source](docs/Building.md) · [Report an issue](https://github.com/YukiYuziriha/heaven-by-lil-grass-block/issues)

## License & credits

Open source under **GPLv3 + AGPLv3**: project-owned code retains [GPLv3](LICENSE), with JUCE used under its [AGPLv3](COPYING.AGPLv3) option. See [licensing and corresponding source](docs/Licensing.md) for combined-work and redistribution terms, and [historical source downloads](docs/Historical-Source.md) for older releases.

[Third-party notices](ThirdParty) cover JUCE, CLAP/CLAP JUCE Extensions, the VST3 SDK, Signalsmith Stretch/Linear, the GPL-covered [Vital filter subset](ThirdParty/Vital/README.md), and [Pixelify Sans](ThirdParty/PixelifySans-OFL.txt) and [Oxanium](ThirdParty/Oxanium-OFL.txt) under the SIL Open Font License 1.1. Embedded dependency notices also apply. Convolution uses original synthetic Church, Hall, Room and Plate IRs.
