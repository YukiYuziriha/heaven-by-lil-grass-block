# HEAVEN by lil grass block

**The plugin might have critical bugs leading to severe performance losses.**

**Build a vocal stack. Split it into parallel effects. Or run just the delay.**

HEAVEN is an open-source audio effect for **Windows x64 · CLAP and VST3**. Turn one take into **up to eight generated voices plus an independent Lead**, shape each branch, and bring it all back together in a modular effects graph. Stack, Routing and FX Only are three views of the same patch. The editor reopens in the last selected view. Each view remembers its own window size: Stack and FX Only resize vertically, and Routing can resize both ways without going smaller than Stack.

[Download the latest release](https://github.com/YukiYuziriha/heaven-by-lil-grass-block/releases/latest) · [3D EQ](#3d-eq) · [Install](#download--install) · [First patch](#first-patch) · [Routing](#routing-in-neon) · [Grass Block](#grass-block-theme)

## 3D EQ

**Frequency and gain are just the first two dimensions.** Give any of the eight bands its own **Depth**: leave a surgical cut at 0% for direct EQ only, then push a different band back for a spatial effect. The live input spectrum runs beneath the band curves, so you can see where your signal sits as you shape it.

![HEAVEN’s 3D EQ in the Main Bus FX rack, with two colored band curves above the live input spectrum and Frequency, Gain, Q, and Depth controls beside the plot](docs/showcase/3d-eq-1.16.8.png)

Drag the diamonds to shape your bands, middle-drag to orbit the plot, or switch to **Top** or **Front** when you want a flat view. Add **3D EQ** in the Main Bus FX rack, or drop it anywhere in your Routing patch and open the graph in a resizable window from the Routing inspector.

*The curves show each band’s settled direct EQ response, not the spatial return or live dynamics. Windows x64 CLAP and VST3 builds for v1.16.8 are in [`Windows-x64`](Windows-x64/).*

## Routing in Neon

![Neon Routing at 100% Motion: Lead through Granular to Output, with a separate Delay and Reverb wet path](docs/showcase/neon-routing.gif)

*Neon Routing in v1.15.1, with visual motion set to 100%.*

**Echo the grains, not the vocal.** A wet pocket lets you build an effects chain inside an effect without sending its dry signal through that chain. In v1.15.1, the pocket is visible right on the Routing canvas: patch **Granular Wet Out → Delay → Reverb → Granular Wet Return**. Granular’s ordinary output stays connected, and its **Mix** blends the entire wet chain with its untouched dry path.

Wet paths can branch into parallel effects, too. Drop a disconnected node onto a highlighted cable to splice it in; one Undo restores the original cable and node position. [Patch your first wet path](docs/Getting-Started.md#shape-only-the-wet-signal).

## Grass Block theme

![Grass Block Stack at 100% Motion, with pixel-style controls, voice cards and moving meters](docs/showcase/grass-block-stack.gif)

Grass Block gives Stack pixel lettering and blocky textures without changing how the patch sounds. Use **Skin** to cycle between Device, Neon, Spectral and Grass Block. New instances start in Neon; saved patches retain their skin.

[Browse earlier effect demos and capture notes](docs/showcase/README.md).

## What you can make

- **Doubles and layered harmonies.** Shape pitch, fine detune, formant, gain, pan, delay and motion per generated voice, with independent Lead edits. Start clean or pick from [30 factory presets](docs/Factory-Presets.md).
- **Parallel and multiband effects.** Give voices their own FX, split signals into two or three bands, and recombine branches with Dry/Wet mixers. Main Bus FX tabs edit the same nodes as Routing.
- **[3D EQ](#3d-eq).** Shape each band in frequency, gain, and depth over a live input spectrum.
- **Auto Level.** Set a sustained RMS target for a vocal or bus, watch the gain correction, and blend it in with the shared Mix slider. No lookahead or added latency.
- **Spectral crossbreeds.** Blend a donor’s spectrum into your vocal with Spectral Morph’s **MAIN** and **DONOR** inputs, Magnitude and Envelope modes, and donor Freeze. Feed it an internal branch or the raw mono/stereo host sidechain, independent of the Sidechain card.
- **Recorded doubles.** [Blend a host sidechain into the Lead](docs/Getting-Started.md#blend-a-recorded-double-with-sidechain), raw or shaped independently with the Sidechain card.
- **Glitch fills and evolving patches.** Grab a phrase and fire reverses or ratchets with MIDI-triggerable Vocal Glitch. Modulate supported controls with LFO or Random and save the whole patch as a preset.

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
