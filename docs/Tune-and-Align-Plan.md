# HEAVEN tuning and recorded vocals

The first milestone is a 1:1 sound match to Mercurial Tones Siren 1.1.9 across
0–400 ms Retune. The end workflow is one HEAVEN instance for arranging and
aligning real takes, with separate stereo feeds to the existing Lead, Doubles
and Backing chains in Bitwig. Tune is an FX node. Align stays a tab.

This is a plan. All performance targets and listening criteria below are
provisional until measured. Track results per version and keep failed cases.

## 1. Characterize Siren before selecting an engine

1. Record the reference binary hash, version, host, sample rate, block size,
   input range, key, scale, mode, latency setting and complete parameter state.
   Enumerate the actual parameter ranges and automation curves. Establish a
   repeatable offline VST3 render and measure run-to-run variation.
2. Reverse engineer the tuning path. Use targeted disassembly and decompilation
   to investigate pitch analysis windows, update intervals, voicing decisions,
   note selection, correction smoothing, formant handling and synthesis.
   Test each inference against renders. Keep proprietary code, decompiler
   output, binaries and reference audio out of the repository. Implement from
   a written behavioral specification with independently written or compatible
   open-source DSP. Mark unresolved behavior explicitly.
3. Collect dry, isolated, uncorrected vocal takes with permission for testing.
   Include low and high registers, soft and belted singing, rap, breathy
   phrases, slides, fast runs, vibrato, sibilants and real lead/double pairs.
   Save provenance and usage terms. Hold out entire singers for final tests.
4. Generate controlled vowels, slow upward and downward sweeps across note
   boundaries, pitch steps of different sizes, vibrato sweeps, noise bursts
   and silence. Use these to isolate timing, note hold, octave errors, onset
   behavior and artifacts. Measure both reported delay and actual input-to-
   output delay, including the time until a new pitch is corrected.

Start with Classic at 100% wet, full correction, fixed key, zero Humanize
and Flex. Compare default Note Hold with zero. Sweep Retune through
0, 1, 5, 10, 20, 40, 80, 120, 200, 300 and 400 ms, then test unseen values
and automated sweeps. Repeat in Natural and across available latency modes.
Isolate Amount, Note Hold, Humanize, Flex, vibrato and formant controls one
at a time, then test interactions. Record the actual 400 ms response curve
on long sustained notes and on phrases shorter than 400 ms.

Reference links: [Siren controls](https://shop.mercurialtones.com/products/siren)
and [HEAVEN architecture and validation](../AGENTS.md).

## 2. Compare foundations and converge on the reference

Evaluate [x42 Auto Tune](https://github.com/x42/fat1.lv2) and
[Autotalent](https://packages.debian.org/source/sid/autotalent) as candidates. Check
their lineage, licenses, dependencies and real-time behavior before reuse.
Benchmark HEAVEN's existing pitch tracker and Signalsmith path alongside
them. Score detection, correction law and resynthesis separately so a good
tracker can be paired with a better sounding shifter.

Build a time-aligned A/B and difference player with raw and loudness-matched
audition, pitch overlays and loopable transitions. Preserve raw timing for
latency measurements. Match in this order:

1. At 0 ms, match note decisions, switch timing, pitch flattening, consonant
   handling and the audible edge on each transition.
2. At 400 ms, match the shape and extent of correction, including direction
   changes before settling. Fit intermediate settings and test automation.
3. Match the secondary controls and latency modes against the same material.
   Recheck both endpoints after every change.

**Sound gate.** Compare sample-aligned residuals where the reference is
repeatable. Report exact nulls separately from perceptual matches. Track
wrong-note time, median and 95th-percentile pitch error in cents, transition
timing in ms, overshoot, spectral envelope and transient differences. Compare
against reference repeatability and set tolerances before opening the holdout
set. Run randomized blind A/B/X trials by singer and Retune range. Record
trial counts, results and audible misses. A recognizable mismatch in hard
snap or slow correction blocks sign-off even if average pitch error is small.
Keep iterating or document the remaining gap before claiming parity.

## 3. CPU and latency budget from the first render

Run this work throughout steps 1 and 2. Minimize CPU and latency together
subject to the same sound gate. Compare against Siren on the same machine
and matched settings. Aim to equal or beat its measured CPU and delay.

- Measure 44.1, 48 and 96 kHz at 32, 64, 128, 256 and 512 samples plus
  irregular blocks. Test one, three and eight active instances, both silence
  and dense vocals. Log CPU per audio second, p99 and worst callback time,
  deadline misses, reported latency, measured delay and pitch lock time.
- Profile first. Reuse prepared buffers and phase tables, cache unchanged
  coefficients, vectorize hot loops and avoid redundant analysis on identical
  inputs. Keep allocations, locks, file access and UI work off the audio thread.
- Separate Retune time from processing delay. Test short analysis hops,
  lookahead and low-register tracking together. Reject speedups that introduce
  octave jumps, weaker snaps, changed formants or worse sustained notes.
  Keep the lowest-delay passing configuration and publish measured tradeoffs.

## 4. Ship Tune as a HEAVEN FX node

Use the validated DSP in the usual rack and Routing entry points. Support
per-voice placement before summing, full parameter recall, automation,
latency-compensated bypass and true dry/wet Mix. Test parallel paths,
transport seeks, resets, offline bounce and old sessions in CLAP and VST3.
Verify the integrated node against the offline reference suite in Bitwig.

## 5. Extend the artifacts after parity

Keep a neutral setting that reproduces the matched engine. Prototype controls
on individual note transitions and compare them at matched loudness.

| Control | Audible experiment |
| --- | --- |
| Impact | Soften or exaggerate the pitch jump and brief overshoot at a switch. |
| Duration | Stretch or shorten the transition artifact independently of Retune. |
| Shape | Move between a single sharp step, a short rebound and a stepped glide. |
| Texture | Vary the buzz or grain around transitions while keeping held vowels stable. |

Test repeated fast notes, whispers and note-boundary chatter. Bound gain and
pitch excursions. Confirm neutral settings reproduce the baseline and check
the CPU and latency cost of each extension.

## 6. Align recorded takes and feed Bitwig

Keep the existing Local and Shared reference timelines. Drop clips into
tempo-linked lanes, set the lead as guide, select doubles and backing takes,
then Align All. Allow original/aligned audition and per-take timing strength.
Default backing harmonies to timing-only alignment. Verify drag from Bitwig
with trimmed clips, offsets and tempo changes. Support file drop and existing
capture when host drag supplies insufficient clip information.

Assign each recorded lane to a voice slot in place of its generated source.
Preserve generated voice settings on source changes. Feed the selected take
into the existing voice routing before any optional Tune node. Tune individual
monophonic takes before summing them. Save clip positions, sources, alignment
edits and output assignments with the project.

| HEAVEN stereo output | Default assignment | Bitwig destination |
| --- | --- | --- |
| 1 Main / Lead | Guide only in split mode | Existing Lead chain |
| 2 Doubles | Sum of aligned doubles with their pan and gain | Existing Doubles chain |
| 3 Backing | Backing voices | Existing Backing chain |

**Minimum delivery is two independent stereo outputs.** Target three.
Make the extra buses optional and preserve the original stereo mix for old
sessions. Allow Routing to assign any voice or branch to a named destination.
In split mode a take feeds its selected destination once. Avoid duplicating
the guide through input monitoring or summing the split stems back into Main.

Prototype the bus layout before finishing the timeline UI. In Bitwig, open
the multi-out chain selector, add the output chains and select each via
Audio Receiver on its existing destination track. Verify the actual names,
tap points and monitoring setup in both formats. Save a tested routing recipe.
[Bitwig multi-output guide](https://www.bitwig.com/userguide/latest/vst_plug-ins/)

**End-to-end gate.** Import a lead, two doubles and two harmonies. Align,
route and solo each destination. Verify isolation with distinct test signals,
then listen through the existing Bitwig chains. Check pan, gain, timing,
latency compensation, loop boundaries, bounce and project reopen. Muting
Doubles must remove only the doubles. The other tracks must keep their own
compression, tuning and effects in Bitwig.
