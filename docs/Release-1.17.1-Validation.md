# HEAVEN 1.17.1 Windows validation

## Changes

- **Latency readouts.** A settings gear (top left, replacing the HEAVEN square) opens a menu with two saved checkboxes: **node latency** and **plugin latency**. Node latency shows each FX tab's prepared latency in FX Only, a small tag on every Routing node, and Multiband's *Active* latency with `| … pending` while a Linear Phase request waits for the host. Plugin latency shows the total reported to the host, with `(pending)` until the host applies a change.
- **3D EQ drag and release.** The native 3D EQ surface no longer drops the plot when a Routing card is dragged and released (the known issue in 1.17.0, issue #1). An automated check covers it; it has not been confirmed in a host.
- **EQ band count.** Changing the band count refreshes the band controls.
- Includes everything in 1.17.0 (Keytrack and Envelope).

## Checks

Windows x64 Release CLAP and VST3 built through `tools/Invoke-HalfCpu.ps1`; both packaged binaries report version 1.17.1 and are newer than every source input. The full CTest suite was run through the same wrapper: **69 of 78 tests passed, 9 failed.**

The nine failures were compared against a build of the 1.17.0 code (`main` plus one panel-only commit) and are **not new**:

- `VocalStackRoutingBackend`, `VocalStackFxAutomation`, `VocalStackSidechainProcessor`, `VocalStackMainBusFxRackUi`, `VocalStackGrainSnapshotUi`: same failure on both.
- `VocalStackRoutingActivationHost` ("Held A5 did not settle to tracking plus envelope"): same failure on a freshly rebuilt 1.17.0 baseline, three of three runs.
- `VocalStackEditor`, `VocalStackControlLayoutUpdate`, `VocalStackUtilityVisualUpdate`: same failures on both. Two of the Editor failures report an idle control that requests keyboard focus; the component is the same on both builds, only its child index differs because 1.17.1 adds the settings gear and latency label.

These failures remain open and are known issues of this release. The idle-control keyboard-focus failure matters for Space-for-transport in a host; it predates this release and its source has not been identified.

The Editor and Rack UI fixtures are wider than the second monitor available for this validation, so they were run on the **primary monitor** (explicit user approval) through `HEAVEN_GUI_TEST_DISPLAY=primary`, an opt-in switch added to the test display helper. The default remains the non-primary display, and the test log states which display was used. The latency screenshots were rendered offscreen and were not placed on a physical monitor.

The build log recorded in `Windows-x64/BUILD-PROVENANCE.json` is a no-op re-check of the completed Release build, because the log of the original full build was overwritten by that re-check. The binaries were validated by version and modification time against the source inputs.

Installed copies were not touched and Bitwig was not opened. These checks do not substitute for listening or host-specific transport validation.
