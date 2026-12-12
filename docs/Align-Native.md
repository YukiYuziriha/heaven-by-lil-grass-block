# Align native implementation plan

Baseline d249827 includes Tune in Stack and Routing. Preserve Tune automation, latency and existing buses. The reference controller previously exposed Local, Shared and remote guides. These were not eight audio outputs.

1. Keep original left and right samples through import, edits, project recall, stretching and WAV export. Test with opposite polarity and right-only signals. Reject unsupported channel layouts explicitly.
2. Map Local to Voice 1 and add Voices 2–8. Select any lane as the alignment guide. Render stereo away from the audio thread, replace occupied voice sources during host transport and check seek, stop, tempo and latency. Empty lanes retain generated voices.
3. Port the arranger and clip event editor from Align-Prototype.html. Check tools 1–6, move/copy previews, reversible cuts, Alt stretch, Shift snap bypass, Ctrl zoom, Alt pan, undo, close joins, manual fade width and curve handles. Keep Space available to the host.
4. Verify save/reopen, shared guides, exports, all skins and both Windows plugin formats. Test DAW drops separately from filesystem drops.

5. Add Main, Out 2 and Out 3 in Routing and expose matching stereo ports in CLAP and VST3. Check independent signals and latency in both formats, then confirm the destination names and routing in Bitwig.
6. Align a selected clip or audio event to the current reference with one action. Keep the original and the aligned stereo render in project state, and switch between them in the clip controls. Alignment uses the existing timing engine. Tune handles pitch separately.
7. Make arranger clips and audio events draggable as WAV from Heaven to the DAW. Export the version currently selected for playback.

Bitwig's 6.1 release notes list project clip and time selection drag to audio-file plugins under 6.1.5. The inspected 6.1.0 installation predates that feature. A .bwclip container can include multiple sources, non-audio data and arrangement edits. Request a rendered audio drop when the container cannot be interpreted faithfully. Do not substitute the first embedded sample.
