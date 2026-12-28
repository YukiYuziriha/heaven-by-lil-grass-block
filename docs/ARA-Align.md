# HEAVEN ARA Align

The Windows VST3 can be built with ARA support by setting `VOCALSTACK_BUILD_ARA=ON` and supplying the pinned Celemony ARA SDK through `VOCALSTACK_ARA_SDK_PATH`. The same HEAVEN plug-in identity, Stack, Align, Routing and FX Only views are used. CLAP and ordinary VST3 sessions retain manual capture and file-based Align. Manual and ARA voice-lane contents, reference selections and aligned versions are saved separately in the project state.

## Working with host clips

1. In a compatible ARA VST3 host, insert HEAVEN as the host's ARA effect on the relevant audio tracks or clips. In REAPER, place it first in the track FX chain.
2. Open **Align**. A newly connected instance enters ARA mode automatically. Assigned regions from the document appear in the existing arranger without a capture, import or group-link step. The status shows the number of synchronized regions and any unavailable or read-only lanes.
3. Click **REF** on the guide track's lane. Click **Align** on a dub lane or selected clip. HEAVEN uses the Time, Pitch, Level and Detection settings. **Tune** is a separate offline render with the oldest working Tune effect on the instance. Use **Original / Processed** to compare versions. **Monitor** enables local audition. It does not control normal ARA host playback.
4. Local ARA edits play through the corresponding Real voice. Edits to regions owned by a different playback role in the same document are published to that role, where its own HEAVEN instance handles track mixing and effects. Discovery alone leaves original playback unchanged; a deliberate edit claims the region.
5. Host item additions, removals, moves and source changes refresh the arranger automatically. An unchanged binding keeps its edit, reference lane and version. A compatible move preserves its edited snapshot; altered source/slice or incompatible tempo falls back to fresh source audio. The DAW still owns external item boundaries.
6. Switch to **Manual** at any time for the independent manual arrangement. Manual capture/import and shared-reference controls remain available there.

ARA defines a document-scoped model. Regions in the same ARA document are automatically visible across assigned tracks. The standard does not give a plugin a reliable global project identity for joining separate host document controllers. Independent ARA documents therefore remain isolated; HEAVEN never joins them by a shared name or by guessing which project is open. If a host exposes tracks as separate documents, this automatic discovery cannot cross that boundary.

## Scope and recall

- Straight mono/stereo host regions, including trimmed source offsets, are supported by the adapter. Host timestretch, shared audio modifications, overlapping items in the same lane, and complex multi-event mappings are outside its supported scope. Use separate voice lanes for overlapping dubs.
- Host item placement and length are owned by the DAW. Detail edits are bounded to the item. Move or trim the host item in the DAW and the automatic synchronization will refresh its mapping. A changed source, position, slice or ARA tempo map invalidates the old playback binding. A direct host reference is refreshed automatically when the host source becomes available again. The arranger can retain the old edit snapshot, and the host's dry audio is used while the replacement is unavailable.
- Saved HEAVEN state includes both lane banks, the host binding identity and source fingerprint, trimmed PCM, settings, and clip versions. The ARA document archive additionally stores each published remote region's owner, current edited PCM and mapping for host recall. The existing offline worker prepares immutable playback for repeated playback without rerunning alignment. Host clone, cross-project drag and archive-only restoration have yet to be verified in a real ARA host.
- The VST3 ARA host workflow needs real-host verification of discovery, clip selection, save/reopen, transport, offline bounce, source modification and routing. A successful build or regular plugin regression run alone does not verify these behaviors.

[Manual Align workflow and shortcuts](Getting-Started.md#align-recorded-voices)
