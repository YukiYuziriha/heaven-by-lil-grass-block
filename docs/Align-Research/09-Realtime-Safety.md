# 09 — Real-time safety design and critique of VoxSync's threading

## 1. What VoxSync does (`plugin/src/lib.rs`, `src/host.rs`, `src/ui.rs`) and why not to copy it [SRC]
| Behaviour | Problem for HEAVEN |
|---|---|
| `process()` takes `self.host.try_lock()` on a `Mutex<HostState>` that the **GUI thread also locks every frame** (`ui.rs daw_transport`, `poll_host`, `lanes` all `h.lock().unwrap()`). On contention `process()` returns `ProcessStatus::Normal` **without touching the buffer** → in a mid-chain insert the signal passes through *unaligned* (inaudible switching glitches between aligned and raw). | Lock shared with the UI = priority inversion/glitches. HEAVEN rule: "Audio callbacks must not allocate, lock …" (`AGENTS.md`). |
| `st.dub.push(d)` / `st.guide.push(g)` in capture | `Vec` growth = heap allocation/realloc on the audio thread once beyond reserve (60 s at init, 300 s at arm). Unbounded. |
| `st.aligned.clone()` (an `Arc`) in the audio path and its drop on audio thread | If the GUI replaced the result meanwhile, the audio thread can drop the last reference → **frees megabytes on the audio thread**. |
| Capture state, results and UI in one struct | No separation of audio/worker/UI ownership. |
| Worker `std::thread::spawn` per job, cancel/progress atomics (`ui.rs:228`) | Good idea; keep. Cancellation checkpoints are sparse (`dsp.rs`: DTW every 64 frames, WSOLA every 256). |
| Mono down-mix, writes the same value to all channels | Destroys stereo. |
| No latency reporting; relies on timeline position only | OK for pre-render design but needs anchor verification (doc 06). |

## 2. Proposed design for HEAVEN
**Three domains, one-way lock-free hand-offs:**
1. **Audio thread:** (a) *capture tap* writes into a **pre-allocated** single-producer buffer (`std::vector` sized at arm on the message thread; audio only writes via index + `std::atomic<size_t> written` release-store); no growth, hard cap, overrun → end capture flag. (b) *Playback* reads an immutable `AlignClip` via an **atomic pointer** (`std::atomic<const AlignClip*>`) obtained once per block (acquire). (c) Anchor check and cross-fades use only preallocated state.
2. **Worker thread** (HEAVEN-owned, low priority, one per process queue): receives a *copy* of the capture, runs analysis/DTW/render (cancellable at ≤ 5 ms checkpoints), builds a fresh immutable `AlignClip` (aligned audio, map, confidence), and **publishes** it by atomic exchange into a pending slot.
3. **Message thread:** owns lifetime. It swaps the pending clip into the *active* slot at a safe point (HEAVEN pattern: bounded graph publication/reclamation, `Routing.h`, "bounded graph publication/reclamation" from `docs/Sidechain-SpectralMorph-Integration.md`), and frees the **retired** clip only after the audio thread has acknowledged the new pointer (epoch counter incremented by audio each block; retire list reclaimed when `audioEpoch > retireEpoch`). The audio thread **never frees**.
- Reuse existing HEAVEN primitives (`…Bridge.h`, `Routing.h` retire/collect pattern) rather than new frameworks (AGENTS.md: avoid frameworks for hypothetical features).
- **Near-zero overhead when disabled:** `if (!alignActive.load(relaxed)) return` at the top of the Align hook; no capture tap; pointers pass through untouched. Test = bit-identical output + B7 benchmark.
- **Bounded resources:** max capture 180 s (configurable ≤ 300 s), max clip 1 per instance, global job concurrency 1–2, memory budget check at arm (refuse with message), worker never allocates on the audio side.
- **Cancellation:** `std::atomic<bool>` per job; closing editor does *not* cancel (alignment independent of tab visibility); host `releaseResources`/destructor cancels and **joins** the worker before the processor is destroyed.
- **No latency surprises:** reported latency unchanged (`setLatencySamples(engine.latency())`).
- **Denormals/NaN:** `juce::ScopedNoDenormals` already in `render` (`:658`); cache validated finite at publish.
- **File I/O:** none on audio; export/cache via message/worker threads only.
- **Sample-position jumps:** `positionJump` logic already exists for glitch clock (`PluginProcessor.cpp:~690`); reuse its discontinuity detection to reset cross-fades.

## 3. RT-safety tests required (doc 11)
Allocation tracker/`operator new` hook around `render` with Align enabled (capture + playback); TSAN-style stress where UI/worker hammer publication while audio renders 1e6 blocks; destruction during analysis; abrupt host stop; and xrun measurement (B8).
