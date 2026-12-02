# 3D EQ UI integration plan

## Goal

Integrate the standalone `SpatialEqView` into HEAVEN as a visual and interactive layer over the existing 3D EQ. Reuse its OpenGL implementation; retain the standalone preview.

**Hard boundary: do not edit or refactor the 3D EQ DSP or the audio processing path.** The renderer reads existing parameter and analyzer snapshots. User gestures write only through the existing parameter system, just like the current controls. Preserve the algorithm, coefficients used by processing, routing, latency, parameter IDs, automation, and preset compatibility. Do not add analyzer taps, per-band signal processing, or audio-thread work for the visualization.

## Preflight: unfinished work and branches

- Inspect the unfinished, uncommitted changes in `source/CMakeLists.txt` and `source/src/ToneEffectPanel.h` before editing. The panel change was incomplete when last inspected. Preserve useful work, finish or correct it deliberately, and do not silently discard it.
- Recheck branch and worktree status before integration. The previous audit found `auto-level`, `sidechain-release`, `spatial-slot-reuse`, `wet-pins`, and `wet-pockets` exactly merged into `spatial-eq-research`. `spatial-ui-stack` had patch-equivalent commits there, while `spatial-ui-fx` and `spatial-volume-match` each had a commit outside its ancestry. Verify whether any relevant work needs integration; do not assume patch equivalence means identical behavior.
- Preserve uncommitted work in other worktrees. The last audit found untracked files in `plug1-auto-level` and tracked changes in `plug1-spatial-slot-reuse`. Do not delete branches or worktrees without explicit approval.
- Keep all implementation and the eventual push on `spatial-eq-research` unless directed otherwise.

## Implementation

1. Before installing anything, back up the currently installed CLAP and VST3 locally. Verify the backups and provide a command to restore both formats if the new installation is broken. Do not replace binaries loaded by a host.
2. Integrate the existing standalone 3D visualization into the plugin's 3D EQ panel. Use a single general input spectrum from existing monitoring and extrude it along depth. No mid/side display, stereo-spread requirement, or artificial stereo-depth data. Depth places each band's visuals along Z; it is not inferred from the audio.
3. Make the 3D EQ graph interactive like EQ8: add, select, move, edit, and remove bands. Preserve host automation and existing parameter behavior. Depth is edited through its control.
4. In the Routing side panel, show a smaller graph with an **Expand** button that opens a larger, resizable subwindow.
5. In Stack and FX Only, make the graph fill the FX container's width with a fitting height. Place the UI controls below the graph; do not show an Expand button.
6. Build the CLAP and VST3, verify the installed binaries, then commit and push. The user waived the test run for this delivery. In-host visual verification and a deterministic pre/post audio comparison remain follow-up checks.

## Graph camera views

- Add **3D**, **Top**, and **Front** buttons at the top right of the graph. **3D** is the default and allows middle-mouse orbit. **Top** and **Front** are fixed orthographic views: frequency × depth from above, and frequency × gain straight on.
- Orbiting close to straight-on snaps to the exact orthographic **Front** view and selects the **Front** button. Middle-dragging away from Front, whether it was reached by snapping or by clicking the button, resumes perspective orbit and selects **3D** again. Use a slightly wider release threshold than the snap threshold to prevent flicker. All three buttons remain usable and switch views directly.
- These controls change only the camera; they do not edit band settings or affect audio.

## Per-band spectrum overlay

- Draw the input spectrum extrusion once; it is already visible at every depth. At each band's Depth, draw only the tinted difference between the existing spectrum surface and that surface plus the band's settled direct response in dB. Boosts extend above the existing surface and cuts are marked below it; draw nothing where the band contributes no change. Do not draw another input spectrum or a full per-band after trace. Use the existing log-frequency grid and the host sample rate.
- This is a per-band **visual delta**, not measured per-band output or a representation of the spatial return, the combined EQ, or live dynamics. Reuse an existing read-only response path if available. If an exact response would require editing the DSP, flag that limitation rather than refactoring the DSP or silently drawing an inaccurate curve.
- Compute outside the audio thread. Cache band responses until relevant parameters or the sample rate change. Reuse the same analyzer frame for every overlay; no extra audio-analysis FFTs, audio taps, or filters applied to the signal. The separate response worker uses a private, unmodified `SpatialEq` and measures its settled impulse response at zero Depth with dynamics off. The finite measurement and 192 display samples can understate very narrow extrema.
- Front composites one net delta against the existing input surface by summing the settled band responses in dB. It is not a measured post-EQ spectrum or a separate static curve. 3D and Top retain the independent per-band deltas.
