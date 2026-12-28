# Getting Started

[Overview](../README.md) · [Build from source](Building.md) ·
[Detailed manual/history](Manual-and-History.md)

## Install on Windows x64

This guide covers **HEAVEN by lil grass block v1.15.1**. Choose the format your
host supports; installing both is optional. No installer or source build is
required to use the supplied binaries.

1. Download and extract the **Windows x64 ZIP** for the version you want from
   [GitHub Releases](https://github.com/YukiYuziriha/heaven-by-lil-grass-block/releases). Open the
   extracted `HEAVEN-<version>` directory to find the paths below.
2. Close hosts that currently have HEAVEN (formerly Vocal Stack) loaded. Do not force replacement
   of a locked plugin or terminate the host to install it.
3. Copy the appropriate item:

   | Format | From the extracted ZIP | Per-user destination |
   | --- | --- | --- |
   | CLAP | `Windows-x64/CLAP/HEAVEN by lil grass block.clap` | `%LOCALAPPDATA%\Programs\Common\CLAP\` |
   | VST3 | **Entire** `Windows-x64/VST3/HEAVEN by lil grass block.vst3/` folder, including `Contents` | `%LOCALAPPDATA%\Programs\Common\VST3\` |

   System-wide alternatives are `C:\Program Files\Common Files\CLAP\` and
   `C:\Program Files\Common Files\VST3\`; writing there may require administrator
   permission. The VST3 inner module alone is not a complete bundle.
4. Keep the included license texts, `SOURCE.md`, font licenses and complete
   `ThirdParty/` notices with your copy.
5. Open the host, check its plugin search folders, rescan, and insert **HEAVEN by
   lil grass block** on an audio track.

The [factory preset bank](Factory-Presets.md) includes 30 patches.
Legacy plugin identities and preset/preferences locations remain unchanged.

## Start with Stack

A fresh instance starts with Gain Rider, Doubler, shared Formant and rack effects
inactive. The lead is audible and global Bypass is off. Enable the controls you
want or load a factory preset; opening a saved session restores its own patch.

Play a vocal through the plugin and start with the main controls:

| Control | Use it for |
| --- | --- |
| Sidechain | Crossfade the Lead branch with the host sidechain before Lead / Stack and Main Bus FX. At 0% it is all Lead; at 100% it is all Sidechain on that branch. A disabled `Sidechain?` means the blend is unavailable in the current bus or routing configuration. |
| Lead / Stack | Balancing the edited Lead against the generated voices. At 100% Stack, no Lead remains. |
| Human | Scaling irregular timing, pitch and tonal motion without overwriting stored voice offsets. |
| Width | Scaling the generated voices' stereo spread. |
| Formant | Shifting vocal resonance independently of musical pitch. |
| Global Mix | Blending latency-aligned untouched original input with the complete processed patch. |
| Output | Final level trim; double-click for unity. It is not a limiter. |

Select the **Lead** card to find **Gain Rider** (formerly Leveler). Turn on
**RIDE** and use the percentage to set the strength. The signed dB readout
shows the live cut or boost before the rack. At 0% correction is off. Gain Rider
evens out phrases rather than setting a target RMS/LUFS; it is not a limiter.
Whole-plugin bypass returns the latency-aligned original input, ignoring Output.

### Select the pitch engine

Open **Settings → Pitch Engine**. **Spectral** uses the original pitch-shifting engine; **Low Latency** uses variable-delay shifting for reduced CPU load. Both use the same pitch, detune and formant controls and retain the same host-reported vocal latency so switching during playback preserves routing alignment. The choice is saved with each instance. Fresh instances and older sessions default to Spectral.

### Add and edit voices

Select a generated voice card to activate/edit custom voices. First activation
initializes from the current Basic settings. **+ Add voice** expands the stack to
up to **eight generated voices**, in addition to the independently editable Lead.
Scroll the voice-card area if needed.

Each generated voice has On, gain, pan, delay, pitch, fine detune, formant, motion
depth and rate. Pitch is musical transposition.
Human scales motion; it does not erase fixed offsets. Independent custom formants
remain active when the shared Formant switch is off.

**On** mutes a voice without removing its settings. Removing an added slot hides
and disconnects it without renumbering other voices; re-adding retains its edits.
The first two generated cards cannot be removed through the UI. **Reset to Basic**
derives a two-voice configuration from current basic controls and removes extra
voice connections without resetting unrelated FX.

## Align recorded voices

1. Drop mono or stereo audio onto any of the eight voice lanes. This enables that voice and selects **Real**, so the lane plays its recordings with silence in the gaps. **Double** and the generated voice count control the Fake voices. Switching modes recalls each set of controls independently. The live Lead has its own route.
2. Voice 1 starts as the timing reference. Use **REF** on any other lane to change it, then click the alignment icon on a destination lane to render its clips offline. To align one clip or event, select it and click **Align**. Use **Original / Processed** to compare versions. File drops leave alignment for you to start.

Use **Tune** on a clip or lane to render pitch correction offline in Manual or ARA. Tune is available when this instance has an enabled, connected Tune effect with a nonzero Mix. It snapshots the oldest eligible Tune's settings and Mix when you click it. **Tune** and **Align** each start from the latest Processed audio if it exists, regardless of which version you are listening to. The **Tuned** and **Aligned** badges record which operations the Processed version contains.

**Monitor** starts disconnected. Turn it on to audition clips or hear the Manual arrangement through this plugin. ARA host playback and WAV export are available independently of Monitor. Export uses the currently selected version.
3. With the transport stopped, use **Play** for the selected clip or event or the triangle to preview the whole lane. This temporarily solos the recording on Main Out before voice and rack processing. Press Esc or start DAW playback to end the preview. The host needs to keep processing audio while stopped.
4. Alt-drag a clip or event body into the DAW to export the chosen version as WAV. If the host supplies a `.bwclip`, bounce the selection to an audio file first.

Open the lower pane to edit a clip's events. Tool shortcuts are **1** Pointer, **2** Time, **3** Pencil, **4** Spray, **5** Knife and **6** Eraser. Drag a header to move, Ctrl-drag to copy, drag an edge to trim or Alt-drag an edge to stretch. Shift bypasses the grid. Ctrl-click clips on one lane and press **Ctrl+J** to join them with gaps preserved. Press **Ctrl+Z** to undo. Ctrl-wheel zooms horizontally, Alt-wheel pans and Shift-wheel changes lane height. While stopped, the timeline follows seeks when the host sends the new position.

The main timeline fits three tracks vertically by default. Custom lane height, horizontal zoom and the manually chosen beat position are recalled when you reopen the plugin window or reload the project.

In Routing, connect Lead, voice, mix or FX nodes to **Main Out**, **Out 2** or **Out 3**. The host sees **Stack Out**, **Out 2** and **Out 3**. In Bitwig, open the device's multi-out chain controls and select a chain in another track's audio input or in an Audio Receiver.

HEAVEN 1.20.3 speeds up CLAP state loading when a project contains long original and aligned recordings. It also speeds up re-enabling a track when the host reloads its plugin state.

HEAVEN 1.20.4 speeds up saving projects with Align recordings. It embeds the original and aligned audio as full-precision samples in the host project, which can increase project size. HEAVEN 1.20.4 opens older projects. A project saved with Align audio in 1.20.4 requires HEAVEN 1.20.4 or later to restore that instance. Each instance's saved state is limited to about 2 GiB.

## Add effects and routing

In Stack, **+ FX** adds an effect to the main-bus rack. Tabs select actual Routing
nodes, not copies of the processors. Use a tab's On switch for bypass, or drag a
tab to reorder an unambiguous serial chain. There are 15 shared additional FX
slots plus the original main Chorale slot—not 16 instances of every effect type.

Open **Routing** for individual-voice processing, multiple branches, independent
Dry/Wet mixers, full-level A/B Splitters and two-/three-band Multiband processing.
Switching the Stack/Routing view does not itself change sound.

- Drag an output pin to an input to connect it. Dragging an already-connected
  output moves its destination rather than adding another branch. Use Splitter
  for two independently wired full-level copies.
- Multiple sources can enter one input with source-aware merge compensation.
  This is not a limiter or a promise of constant loudness for correlated signals.
- Select a cable to edit either endpoint or disconnect it. Undo/Redo supports
  topology edits. Unwired inputs receive silence; disconnected Output is silent
  after the short de-click ramp. An effect can retain a tail after input removal.
- Expand supported node cards for inline controls; **Fit**, wheel zoom and canvas
  panning help navigate a larger patch.
- A branched or auxiliary path can make rack topology controls read-only. Use
  Routing to edit those wires/nodes; the rack will not flatten your graph.

### Harmonics

Add **Harmonics** from **+ FX** in Stack or FX Only, or insert it on a branch in Routing. Start with one band enabled and use the shared **Mix** bar to blend the effect with the source.

- **H1 Dry** sets the dry level inside the effect. **H2–H5** independently set the second through fifth harmonics. The defaults are 0, −12, −19, −24 and −28 dB respectively. Set a level to Mute to remove that contribution. The Solo switches isolate one or more selected harmonic orders; clear every Solo switch to hear all five together.
- **Dynamics** (0–1) controls the level dependence of harmonic generation. **Drive** (−30 to +30 dB) adjusts the level driving that behavior. **Spread** (−1 to +1) changes the stereo distribution of the added harmonics. **Strength** (0–200%) sets the total harmonic contribution.
- **Bands 1–4** run in parallel ahead of harmonic generation. Band 1 becomes low-pass when its lower edge reaches 20 Hz or Pitch Track is enabled, and passes the full range when both edges reach the frequency limits. Bands 2–4 are band-pass. The bands may overlap. Each band has an enable switch, Frequency (Hz), Bandwidth (octaves) and Gain (dB). Band 1 starts enabled, the others start disabled.
- **Frequency graph** is the source editor. Use the four numbered switches to enable sources. Drag a numbered node to change frequency and gain. Drag the selected source edges or use Alt-wheel on its node to set bandwidth. The neutral filled silhouette measures input FFT peak amplitude. Colored strips estimate the cumulative power added by H2-H5 above the input, using the individual order signals after Strength, Spread and Mix. They do not measure the total output spectrum. The selected source has editable gain and bandwidth handles.
- **Track fundamental** makes source 1 follow a qualified detected fundamental from the main plugin input. Drag either full-height search boundary or the shaded interior to constrain the search between 50 and 1200 Hz. The F0 marker shows the qualified fundamental separately from the low-pass cutoff. When no pitch qualifies, source 1 uses the manual Frequency setting in low-pass mode. Drag the tracked cutoff node horizontally or use Alt-wheel to adjust its bandwidth relative to that frequency. Turn tracking off to edit the manual frequency.
- Five vertical level faders sit beside four horizontal shaping sliders. At compact widths, use the Levels and Shaping pages while the graph stays visible.
- **Match** selects phase-aligned processing with 40 ms of routing latency per serial stage. The default mode adds five samples of routing latency. Changing Match can request host reactivation to update delay compensation. The panel displays an active or pending latency readout, and the node's normal bypass preserves the compensated dry path.

With H1 Dry muted and Mix at 100%, the added harmonics can be auditioned on their own. Lower Mix when a small amount of harmonic coloration is wanted without changing the level of H1 inside the effect.

The effect's control workflow was inspired by the public [apulSoft apOpalize manual](https://apulsoft.ch/opalize/opalize-manual.pdf). HEAVEN uses its own harmonic generation, input filtering and phase-match processing.

[Harmonics calibration measurements](Harmonics-Calibration.md) describe the independent DSP model and measured accuracy.

### Multiband

Choose two or three bands and set the crossover frequencies in the Routing
inspector. A Multiband node on the main bus is also editable in **FX Only**;
use Routing for the branch connections. Colored spectra show actual output
before downstream effects; solid curves show the filter response.

- **Linear Phase off (default):** Use the original zero-latency crossover,
  with 24, 48, or 96 dB/oct slopes. The untouched bands recombine to a flat
  magnitude response, but do not null against dry.
- **Linear Phase on:** Choose a Wide, Medium, or Narrow transition. The
  untouched bands recombine to latency-aligned dry. Each serial node adds
  512 samples (about 10.7 ms at 48 kHz). Turning Linear Phase off removes its
  delay. The plugin requests host reactivation when the total delay changes;
  the current mode stays active until the host applies it. The node's separate
  On/bypass button does not change host latency.

### Vocal Glitch

Add **Vocal Glitch** from **+ FX** or Routing. With the vocal playing, hit **Grab**
just after the sound you want. **Length** sets how much recent audio it saves;
**Fire** replays that same audio until you grab again. For exact trigger timing,
route MIDI to HEAVEN: slot 1 uses notes **36** (Grab) and **37** (Fire), on any
channel. Each subsequent slot uses the next pair, as shown in the controls.

- **Pattern:** Triplet Reverse plays three hits with the last one backward;
  Straight Ratchet plays four forwards; Reverse Pickup plays one backward;
  Octave Cut plays at half speed, then cuts in Replace mode.
- **Grid:** Immediate works without transport. The other choices wait for the
  next sixteenth, eighth-note triplet, or quarter-note boundary and require
  running host transport with beat position and tempo. Capture is not quantized.
- **Layer:** On keeps the live vocal beneath the fill. Off replaces it; set the
  slot's Mix to 100% if you want gaps to go silent.
- **Auto:** Opt in to catch phrase tails as the input falls below Threshold.
  Auto uses the same Pattern and Grid and cancels a queued fill if the vocal
  comes back before launch. It detects level changes, not syllables or phonemes,
  and doesn't overwrite your manual Grab.

Place it before long delay or reverb tails if you want Auto to follow the words.
Captured audio isn't saved in presets or sessions. Vocal Glitch adds no lookahead.

### Blend a recorded double with Sidechain

1. In your host, enable HEAVEN’s mono or stereo sidechain input and send the
   recorded double to it. The **Sidechain card** appears beside **Lead** when
   the host enables the bus. This is not cable or signal detection: a host can
   leave the bus enabled without a send or while it carries silence.
2. Switch the **Sidechain** card or tab to **On** to unlock the Stack knob and
   enable the card’s independent voice controls. The knob stays grey and reads
   **Sidechain?** if the switch is off or the blend route is unavailable.
3. Turn up the **Sidechain** knob. It controls **Sidechain Blend** in Routing:
   Lead and SIDECHAIN feed the blend, then its output feeds the Lead side of
   **Lead / Stack**. On older patches, automatic insertion requires a single
   direct Lead cable to the main Mix’s DRY input. Custom wiring is left alone.

Switching the card to **Off** bypasses its processing and passes the raw feed
at the saved blend. It does not mute the feed or reset the blend. The card’s
processing affects the direct SIDECHAIN input of **Sidechain Blend**, not the
raw SIDECHAIN signal used elsewhere in Routing.

With no enabled host sidechain bus, the blend passes Lead through unchanged.
Silence on an enabled bus does not trigger a fallback to Lead. **Lead / Stack**
still balances the resulting branch against the generated voices separately.

### Spectral Morph and sidechain

Morph needs **two deliberately chosen sources**:

```text
Lead / Stack or another internal branch ──> Morph MAIN  ──> Output
Internal donor OR host SIDECHAIN       ──> Morph DONOR
```

1. Add **Spectral Morph** through + FX or Routing. A new Morph connects to the
   **SIDECHAIN** source by default when the graph can accommodate the connection.
2. Route your audio to **MAIN**. For **DONOR**, feed the host's optional mono or
   stereo sidechain, or replace the default connection with another internal branch.
3. Route Morph's output to the next effect or Output. Cycles and unsupported
   serial Morph paths are rejected.
4. Start with Magnitude or Envelope mode, adjust Morph and Smoothing, then try
   **Freeze donor**. Freeze holds captured donor spectra while MAIN keeps changing;
   it is not an audio-loop recorder. Mix blends delayed MAIN and processed audio,
   not MAIN and DONOR.

A direct SIDECHAIN-to-DONOR cable still feeds raw host sidechain audio;
Sidechain card settings do not change it. An unwired/disabled donor supplies
silence, never an automatic copy of MAIN. There is no automatic donor level matching. The SIDECHAIN labels `MONO CONFIG`,
`STEREO CONFIG` and `DISABLED` describe host bus configuration, **not detected host
cables**. A configured but silent bus may legitimately analyze zero audio. Mono
auxiliary input is duplicated to L/R; stereo preserves the two channels.

Freeze requests persist in presets, but captured audio/spectra do not. A recalled
patch may show capture waiting until donor analysis exists. Reset/reprepare clears
the capture. Morph retains MAIN phase; donor-only audio does not excite a silent
MAIN. It is not a vocoder/phase-transfer mode.

### Latency and applying routing

Sidechain Blend itself adds no host latency. Neither raw blending nor the card’s
basic gain, pan or delay controls require extra compensation. Sidechain spectral
settings (pitch, detune, formant, or motion with nonzero depth, rate and Human)
require vocal-processing latency only when **Process** is on and the direct
sidechain feed can reach Output through an enabled blend set above 0%. If another
path already needs that latency, the card does not add it a second time.

An enabled Morph on a path to Output adds 4,096 samples of routing latency;
bypassed or disconnected Morph does not reserve it. Changing the Morph FFT size
does not change latency. Serial Morph dependencies that exceed the routing budget
are rejected.

HEAVEN requests host reactivation only when the total reported latency needs to
change. The host decides when to apply it; until then, the running path and its
reported latency stay aligned. Same-latency routing edits apply without reactivation.

#### Latency readouts

The **gear** at the top left (where the HEAVEN square used to be) opens a settings
menu with two checkboxes: **node latency** and **plugin latency**. Both are on by
default and are saved with the plugin state.

- **Node latency** shows each FX tab's own prepared latency in FX Only (for example
  `10.67 ms`) and a small `0 ms` tag on every Routing node. Multiband also shows its
  **Active** latency, and `| 10.67 ms pending` while a Linear Phase request waits
  for the host.
- **Plugin latency** shows the total the plugin reports to the host. It sits in the
  bottom padding of FX Only, and under the preset strip in Routing. While a
  change is waiting for the host it reads `Plugin latency: 0 ms (pending)`.
- Turning plugin latency off in FX Only gives that bottom space back to the rack.

## Shape only the wet signal

In **Routing**, an FX node’s **Wet Out** (right) and **Wet Return** (left) are
visible on the same canvas, even when the node is collapsed. Add normal FX
nodes and patch them between those pins. For example, wire
`Granular Wet Out → Delay → Granular Wet Return`. Leave Granular’s normal
output connected to the rest of the graph. Its Mix controls how much of the
whole wet path you hear, without sending the dry signal through Delay.

Before patching the wet pins the effect works normally. Once you patch them,
an unwired Wet Return is silent; wire Wet Out directly to Wet Return to restore
the unmodified wet signal. Old wet graphs appear inline with their cables intact.

Drop a **disconnected node** onto a highlighted cable to insert it between
both existing ends. Undo restores its original position and the original
cable in one step. Wet chains can branch within their owner’s wet path but
can’t share cables with the main signal or another wet path. A chain must be
disconnected from the main path before attaching it to a wet pin.

3D EQ’s Wet Out carries its processed signal. Bypassing 3D EQ sends the dry
input to its normal output and bypasses the whole pocket. Multiband can go in
a wet path, and its own band outputs use ordinary cables. EQ8’s wet path follows
its bypass.
Stack is unchanged.

## Modulation, presets and displays

Use **+ Mod** in Routing for LFO and Random sources. Assign supported continuous
controls using the modulation UI; discrete Morph Mode, FFT and Freeze are host
automation controls, not continuous LFO targets. The footer preset browser saves
full patches. Copy settings/Paste transfers settings between instances. Open
the skin dropdown in the header to choose **Device**, **Neon**, **Spectral**,
**Grass Block**, or **Meadow**. Fresh instances start in Neon. Meadow uses
sans-serif controls and a faint soil texture inside the routing graph. Its Relay layout
places a searchable device library beside the signal graph and the node
inspector. Click a device to add it. The **+ Node** menu has the same catalog
and stays available in compact windows. Skin selection is saved with the patch
and leaves its audio routing and processing intact.

Input/output meters show **RMS and sample peak**, not LUFS or true peak.
Compressor/Gate histories show measured attenuation; Morph spectra show analysis
before Mix/Output. Reverb/Convolution/Saturator combine measured histories with
parameter guides. Delay timing and Granular envelope graphics are illustrations,
not recorded echoes or live grain waveforms. See the [showcase notes](showcase/README.md).

## Troubleshooting and support

- **Plugin missing:** confirm a Windows x64 host and supported format; check scan
  paths, complete VST3 bundle contents and the host's rescan/quarantine report.
- **No sound:** check bypass/mutes, Lead / Stack, FX Mix and Output; inspect the
  cables into Output and any required Morph donor. At 100% Stack with no enabled
  generated voices, the voice bus is silent.
- **Visible wiring seems inactive:** a latency-changing edit waits for the host
  to apply the requested reactivation. If it remains pending, re-prepare the plugin;
  transport stop alone does not necessarily apply it.
- **Unexpected levels/artifacts:** reduce extreme pitch/formant/drive values,
  inspect sample peaks and trim Output. Neither Gain Rider nor merge compensation
  prevents clipping or guarantees perceived loudness.
- **Host-specific problems:** report the host and plugin format. Older release
  validation records apply only to their named builds, not to v1.15.1 or to every host.

[Open an issue](https://github.com/YukiYuziriha/heaven-by-lil-grass-block/issues) with version, format,
host/Windows versions, sample rate, block size and minimal reproduction steps.
Include a small preset if useful; do not upload private recordings or personal
paths. Audio examples should be yours to share.
