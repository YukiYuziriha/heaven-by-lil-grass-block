# Heaven Align implementation plan

The workflow is Bitwig → Heaven voice lanes → clip editing → offline alignment → Routing or WAV drag-out. Use [the approved prototype](Align-Prototype.html) as the interaction reference for both editors and keep Heaven's visual identity. Where a requirement below updates the prototype, follow this plan.

## 1. Align layout and voice sources

- Style the Align tab exactly like the Stack, Routing and FX Only tab buttons. Reuse the Stack versions of **Double**, **Global Formant** and **Final Gain** across the top of Align.
- Keep the voice cards expanded below the top controls. Hide the Capture and Analysis blocks from Align while retaining their code and the alignment settings used by renders.
- Put a **Fake / Real** source toggle on each voice card. Fake uses that voice's artificial doubler settings and the incoming signal. Real uses that voice's arranger audio exclusively. Real outputs silence wherever the current position has no audio. The live input and generated double never fill its gaps. The separate Lead source remains available in Routing.
- Save independent Fake and Real settings and the selected mode for each voice. A fresh Real mode starts at the actual neutral defaults, including zero pitch and formant shift, centered pan and unity gain. Fake retains its presets and edits. Toggling either way restores that mode's settings. Check the effect of explicitly adjusted shared controls separately from the stored per-voice settings.
- A successful audio drop onto any voice lane enables that voice and switches it to Real, even if it was off or in Fake. This applies to every voice lane and does not trigger an alignment render.
- Separate recorded voice playback from the artificial Double switch, generated voice count and default Doubler Mix path. If five lanes have clips and only two generated voices are configured, all five recorded voices can play through their assigned routes with Double off. Preserve stereo and the ability to route to any output.
- Provide a visible reference selector on the voice lane headers and a clear marker on the selected reference. Voice 1 is the initial reference. Any voice can be reassigned. Reference selection controls alignment and does not change voice playback mode or routing. Keep Local/Shared group operations secondary so they do not obscure which voice is the reference.

## 2. Bring audio in, align it and take it back to Bitwig

- Accept local audio files and actual Bitwig project clip drops on any voice lane, at the cursor time. Preserve both stereo channels, timing and full source audio. Verify real DAW drops separately from file drops. Test multiple clips, mono, right-only stereo and stereo channels with opposite polarity.
- Treat direct project drag and `.bwclip` file import as separate cases. The earlier Bitwig 6.1 release note check found project clip and time selection drag to audio-file plugins starting in 6.1.5. The 6.1.0 installation inspected at the time predates that feature. Check the actual version in use. Inspect `.bwclip` fixtures for source resolution, multiple events, offsets and edits. Support a case only when Heaven can reproduce it faithfully. Explain when the file needs to be rendered in Bitwig. An embedded WAV alone can omit other sources and edit information.
- Keep one-click alignment for a selected clip or an audio event. Also put an **Align icon on each non-reference voice lane**. One click renders all audio clips on that lane against the selected reference lane using the current Align settings. Support any number of clips within the project's normal limits, including gaps and clips in separate phrases. Keep reference and destination positions in project time. Report clips without usable overlapping reference audio and keep their original audio available.
- Render offline and off the audio thread. Capture the selected reference, project tempo map and current settings at render start. Preserve the originals, clip and event edits, and the previous render if a new render fails. Avoid attaching stale results when clips or the reference change during a render. Make in-progress, completed and failed states visible. Playback reads the chosen result. It does not align continuously.
- Put **Original / Aligned** controls directly in the arranger. A lane action should let the user audition the whole lane before and after alignment. Individual clips and events retain their own selection and can override the lane selection. Save original audio, aligned renders and selections with the project. Make the displayed waveform and exported audio agree with the selection.
- Drag any arranger clip or any audio event directly from its own position in Heaven into Bitwig as a WAV in one gesture. A dedicated drag affordance or a modifier on the clip body may distinguish export from a timeline move. It must leave the edge stretch gesture available. File preparation happens behind the gesture. The user should never have to click Render WAV and then drag from a central button. Verify an actual drop into Bitwig for both original and aligned versions.

## 3. Port the clip interactions from the prototype

Run the same gesture in the prototype and the native plugin and compare the starting hit area, cursor feedback, result while dragging, and result on release. Cover both the arranger and the separate clip-content editor wherever the gesture applies.

| Shortcut or gesture | Expected behavior |
| --- | --- |
| `1` Pointer | Select a clip, move it by its header, drag the edge to trim and use the exact fade handle hit areas. |
| `2` Time | Drag a range. `Delete` deletes the selected range. |
| `3` Pencil | Draw an empty arranger clip or insert from the most recent audio source in the detail editor. |
| `4` Spray | Repeat the selected clip or audio event across the dragged range. |
| `5` Knife | Click to split. Drag to cut at grid intervals as in the prototype. |
| `6` Eraser | Click to remove a clip or event. Drag to clear a range. |
| `Ctrl+J` | Join two or more selected clips on one arranger lane into one container. Preserve every event's timeline position and source. Gaps remain silence inside the new clip. Keep the events editable in the detail pane. |
| `Ctrl+Z` and `Esc` | Undo edits. Escape cancels the gesture or selection and stops clip audition when active. |
| `Ctrl` + drag | Copy. Keep the original visible and show the copy moving. |
| `Shift` + drag | Temporarily bypass snap. On release, use the same snap state and position shown in the preview. |
| `Alt` + edge drag | Stretch in place, even when there is no hidden audio beyond the current edge. Preserve pitch and stereo. |

- One click anywhere inside Heaven gives its Align editor the tool keys while Align is active. Clicking back in Bitwig releases them. No double-click for focus. Protect text entry and leave Space available for Bitwig transport.
- Use six tool icons, with names and shortcuts in tooltips. Show the selected tool's cursor and an under-cursor preview on the ruler, timeline or clip where appropriate. Distinguish the two edges, Alt-stretch, fade handles, moves, copies and cut locations. Make the active tool obvious.
- Show the actual clip or event and its waveform under the pointer during a move. Hide it at its original position until the move ends. Drop, cancel or loss of the drag must clear the preview immediately, without a second click.
- Retain the complete backing audio for every clip and event. Split and trim are non-destructive. Either resulting piece can extend back into its original audio, including material beyond the split. Preserve existing source timing when extending. Keep independent navigation in the clip editor.
- Use the prototype's notch and clip header treatment so the draggable area and edges read clearly in Heaven's theme.
- Provide automatic crossfades at close joins when hidden source audio can cover the fade, plus manual width and curve for clips and events. Keep the minus and X handles at 50% opacity and near their edges by default. Only the handle head can start that fade gesture. Keep the colored clip header and trim edge clear. Preview the actual fade shape and overlap while editing.

## 4. Timeline geometry and navigation

- Start the visible and editable timeline at zero. Clamp pan, selection, clip placement and drop previews at zero. Use zero as the start of the clip-content editor as well.
- Anchor ruler labels and subdivisions to fixed project bars. At one zoom, panning cannot flip the label sequence from odd bars to even bars. Change tick density only at sensible zoom thresholds. Make panning and DAW follow continuous. Move clips, playhead, ruler and grid in one coordinate system.
- `Ctrl` + wheel zooms horizontally around the cursor. `Alt` + wheel pans horizontally. `Shift` + wheel now scales the arranger vertically. Plain wheel keeps ordinary scrolling. Keep horizontal navigation and hit testing consistent in both editors.
- Derive the snap interval from the timeline's visible subdivision at the current zoom. Coarser when zoomed out, finer when zoomed in. Panning keeps the same beat anchors. Shift temporarily bypasses snapping.
- Verify Bitwig transport when playing, looping, seeking and stopped. The user observed that clicking a new playhead position while stopped leaves Align unchanged until playback starts. Measure the installed CLAP and VST3 behavior with an active session and with the host idle. Provide stopped-position follow where the host exposes that position. Document the verified limitation if a format cannot receive the update.

## 5. Routing, compatibility and delivery checks

- Preserve three independently routable stereo outputs in CLAP and VST3. Any compatible audio node can connect to Main Out, Out 2 or Out 3. Verify that Bitwig exposes the named outputs and each can feed a separate DAW effects chain. Check Main Out with its serial FX rack while Out 2 and Out 3 are present and while they carry independent routes.
- Keep the existing Tune FX integration, presets, automation and latency behavior. Validate latency on all three buses and keep render, export and file work off the audio thread.
- Migrate older sessions without losing clips, guide selection, routing or voice settings. Persist per-mode settings, reference, stereo backing audio, clip/event edits, fades, joined containers and aligned versions. Verify them after saving and reopening.
- Test the actual workflow in Bitwig with both plugin formats. Import a lead plus five recorded voices with Double off and only two generated voices configured. Change the reference, align a lane containing several separate clips, switch versions, leave audible gaps, export a clip and an event, and route voices to separate Bitwig tracks. Test the prototype gestures in both editor panes, all skins at narrow and wide sizes, and the shortcut handoff between Heaven and Bitwig.
- Build and run the relevant Windows tests, refresh both packaged plugin binaries, push the implementation branch and install it for a live smoke check when the DAW is closed.
