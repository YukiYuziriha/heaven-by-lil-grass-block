# HEAVEN ARA Align

The Windows VST3 can be built with ARA support by setting `VOCALSTACK_BUILD_ARA=ON` and supplying the pinned Celemony ARA SDK through `VOCALSTACK_ARA_SDK_PATH`. The same HEAVEN plug-in identity, Stack, Align, Routing and FX Only views are used. CLAP and ordinary VST3 sessions retain manual capture and file-based Align. Manual and ARA voice-lane contents, reference selections and aligned versions are saved separately in the project state.

## Working with host clips

1. In a compatible ARA VST3 host, insert HEAVEN using the host's ARA mechanism. In REAPER, use HEAVEN as the first ARA-capable track FX. In hosts that assign ARA by Arranger clip, assign HEAVEN to the desired regions.
2. Open **Align** and switch **Mode: Manual** to **Mode: ARA**. A newly connected ARA instance enters ARA mode automatically. An explicit Manual selection stays in effect. If ARA cannot report the musical timeline, play the project briefly before importing.
3. Select a guide region in the DAW, then select an empty voice lane in HEAVEN. Click **Set selected as reference**. The lane uses the host track name and contains the source slice placed at its project time. If the host exposes no current selection, the instance's assigned playback regions are used.
4. Select the dub regions in the DAW, then choose another voice lane and click **Add selected dubs**. Regions on different host tracks use separate voice lanes, starting at the selected lane. Existing host regions remain at their DAW-owned item boundaries. A dub must have one assigned ARA playback role. Explicitly binding it again from another instance transfers the edit ownership to that instance.
5. Use the existing **Align** lane or clip action and Time, Pitch, Level and Detection settings. The clip detail editor supports edits within the host item. The original and aligned versions are retained. The Real voice uses HEAVEN's existing voice and routing controls. Valid prepared voice audio replaces the original when the selected dub belongs to this instance's playback role. For a dub assigned to another playback role in the same document, its edited PCM is published to the shared ARA document and rendered on that target's own track through its HEAVEN instance. Target-specific voice, FX and routing controls stay with that instance. The target must be in ARA mode. Regions not bound as dubs remain dry at the Align input.
6. Use **Original / Aligned**, the clip detail audition, and the existing export controls as needed. Switch back to Manual to use the independent capture or WAV arrangement.

For hosts that place different tracks in separate ARA documents, publish the guide using the existing HEAVEN shared-group mechanism. Publish from Voice 1 of the guide instance, join that group on the target, and copy the peer's guide snapshot to a reference voice lane. Choose REF there. This assumes both instances share the same project timeline; use the manual WAV arrangement when the time origins differ.

## Scope and recall

- Straight mono/stereo host regions, including trimmed source offsets, are supported by the adapter. Host timestretch, shared audio modifications, overlapping items in the same lane, and complex multi-event mappings are outside its supported scope. Use separate voice lanes for overlapping dubs.
- Host item placement and length are owned by the DAW. Detail edits are bounded to the item. Move or trim the host item in the DAW, then explicitly bind it again. A changed source, position, slice or ARA tempo map invalidates the old playback binding. A direct host reference that became stale must be rebound before starting another alignment. The arranger can retain the old edit snapshot, and the host's dry audio is used while the replacement is unavailable.
- Saved HEAVEN state includes both lane banks, the host binding identity and source fingerprint, trimmed PCM, settings, and clip versions. The ARA document archive additionally stores each published remote region's owner, current edited PCM and mapping for host recall. The existing offline worker prepares immutable playback for repeated playback without rerunning alignment. Host clone, cross-project drag and archive-only restoration have yet to be verified in a real ARA host.
- The VST3 ARA host workflow needs real-host verification of discovery, clip selection, save/reopen, transport, offline bounce, source modification and routing. A successful build or regular plugin regression run alone does not verify these behaviors.

[Manual Align workflow and shortcuts](Getting-Started.md#align-recorded-voices)
