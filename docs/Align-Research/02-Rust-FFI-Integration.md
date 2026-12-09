# 02 — Rust static library + C FFI (Approach A) and the API contract

Applies if approach A or D (doc 03) is chosen. Evidence tags as in doc 01.

## 1. Crate extraction [SRC]
Create a new crate `heaven_align` (own repo or `third_party/voxsync-engine/`) containing only
`src/dsp.rs` and `src/settings.rs` from VoxSync `cd33bb1`. Dependencies after stripping:
`rustfft 6.4.1` (+ `num-complex 0.4.6`, `num-integer 0.1.47`, `num-traits 0.2.19`, `primal-check 0.3.4`, `strength_reduce 0.2.4`,
`transpose 0.2.3`, `autocfg`) and optionally `serde` (drop it: settings cross the FFI as a plain `#[repr(C)]` struct). Licenses from
`cargo metadata` on our harness [MEAS]: all `MIT OR Apache-2.0`. **Removed:** eframe/egui, cpal, hound, symphonia, rfd, png, nih_plug,
nih_plug_egui, xtask, winit (≈ 4 800 lines of `Cargo.lock` collapse to ~15 crates). `Cargo.toml`:
`crate-type = ["staticlib"]` (+ `"rlib"` for Rust tests), `panic = "abort"` is *not* wanted (see §5); keep `unwind` and `catch_unwind`.

Code changes the extraction needs anyway (the upstream engine is not FFI-ready):
1. Replace `AtomicBool`/`AtomicU32` parameters by an owned `Job` struct holding them (they already are std atomics: easy).
2. Remove `soft_limiting` and make window sizes **sample-rate independent** (fixed ms → rounded to a fixed FFT per rate, or resample analysis to 16/24 kHz) — required for repeatability across 44.1/48/96 kHz (doc 01 §2).
3. Return the DTW **cost**/confidence per frame and the raw (unsmoothed) path in addition to the smoothed map (needed for doc 04 gating).
4. Add a mono analysis-feature entry point so the engine analyses a mono mix of the (possibly stereo) dub, and renders each channel with the **same** time map (preserves stereo images).
5. Make cancellation checkpoints cover `analyze`, `yin_track` and `psola` (today only DTW every 64 frames and WSOLA every 256 frames check the flag).

## 2. Cargo inside HEAVEN's CMake (MSVC x64, later Linux) [EST unless noted]
- HEAVEN already fetches dependencies by pin (`source/CMakeLists.txt`, `FetchContent`, JUCE tarball with SHA256, Signalsmith commits). Mirror
  this: `FetchContent` the engine repo at a **commit pin**, then `add_custom_command` → `cargo build --release --target x86_64-pc-windows-msvc --locked --offline`
  with `CARGO_TARGET_DIR` inside the CMake binary dir, producing `heaven_align.lib`; import as `STATIC IMPORTED` with `INTERFACE_LINK_LIBRARIES`
  `ws2_32 userenv ntdll bcrypt` (Rust std needs these on MSVC; verify by link test in milestone M1).
- Use `corrosion` (CMake↔Cargo glue) **or** a 30-line custom command. Preference: custom command, no new CMake dependency.
- **CRT:** HEAVEN builds `MultiThreaded` (static CRT) `CMakeLists.txt:5`. Rust targets default to dynamic CRT on MSVC; set
  `RUSTFLAGS=-C target-feature=+crt-static` for the engine so the static lib links against `/MT`. Mismatch (`LNK2038`) is the #1 expected link failure.
- **Debug vs release:** HEAVEN Debug CRT is `MultiThreadedDebug`; Rust has no matching debug-CRT mode. Always build the engine in `--release`
  (with `debug = true` if symbols are wanted), even in HEAVEN Debug; document this.
- **Reproducibility:** `Cargo.lock` committed, `--locked`, dependencies **vendored** (`cargo vendor`) into the corresponding-source ZIP so
  the GPL "Corresponding Source" step (`docs/Licensing.md`) needs no network. Offline builds in CI must succeed.
- **Symbol visibility:** static lib; export only `heaven_align_*` with `#[no_mangle] pub extern "C"`; the DLL/CLAP boundary hides everything else
  (HEAVEN is a plugin DLL; Rust symbols are linked statically and not re-exported). No `dllexport` needed.
- **Linux (future):** `x86_64-unknown-linux-gnu`, `-C relocation-model=pic` (the plugin is a shared object), link `libdl`, `libpthread`, `libm` via `INTERFACE_LINK_LIBRARIES`.
- **Toolchain pin:** `rust-toolchain.toml` (VoxSync CI uses floating `stable`, `.github/workflows/build.yml` — do not copy). Dev machine here has cargo 1.97.1 / rustc 1.97.1 [MEAS].
- **Build time:** engine-only, release, cold: our harness (same two source files + rustfft + serde) built in **71 s on the HalfCpu subset** [MEAS, includes
  crate download]; incremental rebuild of the engine alone ≈ 5–15 s [EST]. Adds ~1–1.5 min to a cold CI build, ~0 when cached (`Swatinem/rust-cache`).
- **Binary size:** our harness exe (engine + rustfft + std) = 1.1 MB [MEAS]. Static lib linked into the plugin adds ≈ 0.4–1.0 MB [EST] after `--gc-sections`/LTO. Installer impact negligible.

## 3. FFI design rules
- **Ownership:** every handle is an opaque `heaven_align_engine*` / `heaven_align_job*` created and destroyed by Rust (`Box::into_raw` / `Box::from_raw`). C++ never frees Rust memory with `free`; Rust never frees C++ memory.
- **Buffers:** input audio is **borrowed** (`const float*`, `size_t`) for the duration of the call (job copies what it needs at `start`, which is a non-RT call, so C++ may free its capture immediately). Output audio and maps are **Rust-owned**; C++ obtains `const float*` + length via getters and calls `..._result_release`. Zero-copy retrieval is possible (pointer to the Rust `Vec`), valid until release. The audio thread must never hold Rust pointers: C++ copies the result into its own pre-allocated `ProcessedClip` (or the clip is built directly into a C++ buffer with the `_copy_out(dst, cap)` form), then publishes it (doc 09).
- **Panics:** every `extern "C"` fn wraps in `std::panic::catch_unwind`; panics become error code + message (never unwind across FFI). Use `panic = "unwind"`.
- **Threads:** the worker thread is created **by C++** (HEAVEN-owned `std::jthread`, or JUCE `Thread`) which calls the blocking `heaven_align_job_run`; Rust spawns no threads (rustfft is single-threaded here). Avoids Rust's thread-local/DllMain interactions inside a plugin DLL and gives HEAVEN full control of priority/affinity. Cancellation is an atomic read inside Rust at ≤ 5 ms granularity.
- **Multiple instances:** no globals; each job has its own `FftPlanner`. `rustfft` planner caches are per-instance. Two instances in one process (one host, two DLL users) are independent [SRC: no `static`/`lazy_static` in `dsp.rs`].
- **Allocation:** Rust's global allocator on MSVC is the system heap (`HeapAlloc`); we do not mix with HEAVEN's `new`. Large allocations happen only in the worker.
- **Rust toolchain in plugin DLL:** safe. No `DllMain` hooks, no TLS destructors needing detach order beyond std's (std handles). Test unload/reload in a host (Bitwig sandbox) in M1.
- **Versioning:** `heaven_align_abi_version()`; header generated by `cbindgen` (checked in, diff-checked in CI).

## 4. Proposed API contract (architecture, not code)
```
Engine lifecycle
  engine = create(abi_version, &config{ sample_rate, max_seconds, analysis_profile }) -> handle | error
  destroy(engine)                       // idempotent; cancels and joins nothing (C++ owns the thread)
Job (one alignment)
  job = job_create(engine, &params)     // copies params (see below); no heavy work
  job_set_guide(job, f32* mono, n)      // borrowed during call; copied/analysed on run
  job_set_dub(job, f32* ch[], nch, n)   // dub may be 1..2 ch; analysis uses mono mix; render per channel
  job_run(job) -> status                // BLOCKING, called on a HEAVEN worker thread
  job_cancel(job)                       // atomic; callable from any thread
  job_progress(job) -> 0..1000          // atomic; plus phase id (analyse guide/dub, match, render)
Results (valid until job_destroy)
  job_status(job) -> {ok | cancelled | rejected_low_confidence | error}, message (UTF-8, owned)
  job_map(job, &ptr, &n)                // per-guide-frame fractional dub index (smoothed, strength applied)
  job_raw_path(job, &ptr, &n)           // unsmoothed DTW path (for UI curve)
  job_confidence(job, &ptr, &n)         // per-frame match score 0..1 and per-segment flags (silence, gap, rejected)
  job_stats(job, &stats)                // mean/max shift ms, % frames corrected, % frames rejected, cost summary
  job_render(job, ch, dst, cap, &n)     // OPTIONAL: render channel ch with the map into caller buffer (C++-owned)
  job_destroy(job)
Params (versioned #[repr(C)] struct): timing_strength 0..1, max_local_shift_ms, smoothing, transient_preserve 0..1,
  silence_threshold_db, min_confidence, optional pitch/level flags & amounts (default off), reserved[] for forward-compat.
```
Error reporting: integer code + `heaven_align_last_error(job)` string; no exceptions. Progress/cancel: atomics only.
In approach D the render entry is absent (C++ renders with its own stretcher from `job_map`); in approach A it is present.

## 5. Risks specific to approach A
1. A second toolchain in the release pipeline (the AGENTS.md release gate publishes source + installer + checksums for every merge to `main`): any Rust failure blocks every release.
2. Source distribution must include vendored crates (≈ 15 crates, all MIT/Apache) — fine licence-wise, bigger source ZIP.
3. Panics/abort across `catch_unwind` boundaries must be tested (inject panic in debug hook).
4. MSVC/Rust/CRT mismatches (see §2). 5. Contributors need Rust.
Mitigation if A is chosen: engine built from a **prebuilt, checksummed `.lib` artefact** published from the engine repo's CI, consumed by pin — keeps HEAVEN's release pipeline Rust-free but weakens "corresponding source" convenience. (Not recommended; see doc 03.)
