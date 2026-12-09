# Appendix — benchmark harnesses (for reproducibility)

Both were run from a scratch directory **outside the repository** through `tools/Invoke-HalfCpu.ps1`. They are listed here as Markdown only (research-only rule). The Rust harness
includes VoxSync `src/dsp.rs` and `src/settings.rs` verbatim from commit `cd33bb1f153f317d0299608eff5a10b11ff2db7e` (GPL-3.0-or-later) next to the driver below.

## Rust: `Cargo.toml`
```toml
[package]
name = "voxbench"
version = "0.0.0"
edition = "2021"
[dependencies]
rustfft = "6"
serde = { version = "1", features = ["derive"] }
[profile.release]
lto = "thin"
```
Command: `powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools/Invoke-HalfCpu.ps1 cargo build --release --manifest-path <scratch>/bench/Cargo.toml`, then the same wrapper on `voxbench.exe`.

## Rust: driver `src/main.rs`
```rust
mod dsp;
mod settings;
use std::sync::atomic::{AtomicBool, AtomicU32};
use std::time::Instant;

struct Lcg(u64);
impl Lcg { fn next(&mut self) -> f32 { self.0 = self.0.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407); ((self.0 >> 33) as f32 / (1u64<<31) as f32) * 2.0 - 1.0 } }

fn sing(out: &mut [f32], sr: f32, start: f32, dur: f32, midi: f32, gain: f32, vowel: usize, rng: &mut Lcg) {
    let vowels = [(700.0f32, 1200.0f32), (300.0, 2300.0), (500.0, 900.0), (400.0, 2000.0)];
    let (f1, f2) = vowels[vowel % 4];
    let f0 = 440.0 * 2f32.powf((midi - 69.0) / 12.0);
    let s0 = (start * sr) as usize; let n = (dur * sr) as usize;
    let mut phase = 0.0f32;
    let cons = (0.03 * sr) as usize;
    for i in 0..cons.min(s0) { let k = s0 - cons + i; if k < out.len() { out[k] += rng.next() * 0.08 * gain * (i as f32 / cons as f32); } }
    for i in 0..n {
        let k = s0 + i; if k >= out.len() { break; }
        let t = i as f32 / sr;
        let vib = 1.0 + 0.006 * (2.0 * std::f32::consts::PI * 5.5 * t).sin();
        phase += f0 * vib / sr;
        let mut s = 0.0; let mut h = 1.0f32;
        while h * f0 < 5000.0 { let fh = h * f0; let amp = 1.0 / h * (1.0 + 4.0 * (-((fh - f1) / 120.0).powi(2)).exp() + 2.5 * (-((fh - f2) / 160.0).powi(2)).exp()); s += amp * (2.0 * std::f32::consts::PI * phase * h).sin(); h += 1.0; }
        let a = (t / 0.025).min(1.0) * ((dur - t) / 0.06).clamp(0.0, 1.0);
        out[k] += s * 0.06 * gain * a;
    }
}
// density: syllables per second; dub jittered +-45 ms, +-9% duration
fn make(sr: u32, secs: f32, sps: f32) -> (Vec<f32>, Vec<f32>) {
    let srf = sr as f32; let len = (secs * srf) as usize;
    let mut g = vec![0.0; len]; let mut d = vec![0.0; len];
    let (mut r1, mut r2, mut j) = (Lcg(7), Lcg(99), Lcg(1234));
    let step = 1.0 / sps; let mut t = 0.3; let mut i = 0;
    let scale = [64.0, 67.0, 69.0, 67.0, 64.0, 62.0, 64.0, 67.0, 72.0, 71.0, 69.0, 67.0];
    while t + step < secs - 0.3 {
        let dur = step * 0.8; let m = scale[i % 12];
        sing(&mut g, srf, t, dur, m, 1.0, i, &mut r1);
        let sh = j.next() * 0.045; let st = 1.0 + j.next() * 0.09;
        sing(&mut d, srf, (t + sh).max(0.05), dur * st, m, 0.75 + j.next() * 0.3, i, &mut r2);
        t += step; i += 1;
    }
    for (a, b) in g.iter_mut().zip(d.iter_mut()) { *a += r1.next() * 0.0005; *b += r2.next() * 0.0005; }
    (g, d)
}
fn med(v: &mut Vec<f64>) -> f64 { v.sort_by(|a, b| a.partial_cmp(b).unwrap()); v[v.len() / 2] }
fn main() {
    let args: Vec<String> = std::env::args().collect();
    let reps: usize = 3;
    let cfgs: Vec<(u32, f32, f32)> = if args.len() > 1 && args[1] == "quick" { vec![(48000, 10.0, 3.0)] } else {
        vec![(48000,10.0,3.0),(48000,30.0,3.0),(48000,60.0,3.0),(48000,180.0,3.0),(44100,30.0,3.0),(96000,30.0,3.0),(48000,30.0,8.0),(48000,180.0,8.0)] };
    println!("sr,secs,syl_per_s,analyze_guide_ms,analyze_dub_ms,time_map_ms,wsola_ms,process_time_only_ms,process_all_ms,dtw_dir_MB,rtf_time_only,mean_shift_ms,max_shift_ms");
    for (sr, secs, sps) in cfgs {
        let (g, d) = make(sr, secs, sps);
        let cancel = AtomicBool::new(false); let prog = AtomicU32::new(0);
        let s = settings::Settings::default();
        let (mut ag, mut ad, mut tm, mut ws, mut p1, mut p2) = (vec![], vec![], vec![], vec![], vec![], vec![]);
        let mut last = (0.0, 0.0);
        for _ in 0..reps {
            let t = Instant::now(); let ga = dsp::analyze(&g, sr, s.guide_range.hz()); ag.push(t.elapsed().as_secs_f64() * 1e3);
            let t = Instant::now(); let da = dsp::analyze(&d, sr, s.dub_range.hz()); ad.push(t.elapsed().as_secs_f64() * 1e3);
            let t = Instant::now(); let map = dsp::time_map(&ga, &da, &s, &cancel, &prog).unwrap(); tm.push(t.elapsed().as_secs_f64() * 1e3);
            let t = Instant::now(); let _y = dsp::wsola(&d, &map, ga.hop, g.len(), sr, s.render_quality, &cancel, &prog).unwrap(); ws.push(t.elapsed().as_secs_f64() * 1e3);
            let t = Instant::now(); let r = dsp::process(&g, &d, sr, &s, &cancel, &prog).unwrap(); p1.push(t.elapsed().as_secs_f64() * 1e3);
            last = (r.mean_shift_ms, r.max_shift_ms);
            let s2 = settings::Settings { pitch_edit: true, level_edit: true, ..s.clone() };
            let t = Instant::now(); let _ = dsp::process(&g, &d, sr, &s2, &cancel, &prog).unwrap(); p2.push(t.elapsed().as_secs_f64() * 1e3);
        }
        let hop = dsp::hop_for(sr); let ng = g.len() / hop + 1;
        let diff = 0usize; let band = ((s.max_time_shift * 100.0) as usize).max(10).max(diff + 10).min((40_000_000 / ng / 2).max(10));
        let mb = (ng * (2 * band + 1)) as f64 / 1e6;
        let t1 = med(&mut p1);
        println!("{},{},{},{:.0},{:.0},{:.0},{:.0},{:.0},{:.0},{:.1},{:.3},{:.1},{:.1}", sr, secs, sps, med(&mut ag), med(&mut ad), med(&mut tm), med(&mut ws), t1, med(&mut p2), mb, t1 / 1e3 / secs as f64, last.0, last.1);
    }
}
```

## C++: Signalsmith Stretch variable-rate bench (`b.cpp`)
Pins: signalsmith-stretch `88061fd4eda56a2353c5d65c74aa3f4ccf76f9da`, signalsmith-linear `7bb1c8f36794d6980080ce817c91f8da8fe56a66` (include path arranged as `signalsmith-linear/…`). Built with `cl /O2 /EHsc /std:c++20` after `vcvars64.bat`, wrapped by `Invoke-HalfCpu.ps1 cmd.exe /c run.bat`.
```cpp
#include "signalsmith-stretch.h"
#include <chrono>
#include <cstdio>
#include <cmath>
int main() {
    const double secs[] = {10, 30, 180};
    for (int preset = 0; preset < 2; ++preset)
    for (double sr : {48000.0}) for (double s : secs) {
        signalsmith::stretch::SignalsmithStretch<float> st(1);
        if (preset == 0) st.presetDefault(1, (float)sr); else st.presetCheaper(1, (float)sr);
        int outN = int(s * sr), blk = 512;
        std::vector<float> in(size_t(outN * 1.5) + 100000), out(blk);
        for (size_t i = 0; i < in.size(); ++i) in[i] = 0.3f * std::sin(i * 0.05f) * std::sin(i * 0.00003f) + 0.1f * std::sin(i*0.31f);
        long inPos = 0; double frac = 0; int done = 0;
        auto t0 = std::chrono::high_resolution_clock::now();
        double maxBlockMs = 0;
        while (done + blk <= outN) {
            double rate = 1.0 + 0.25 * std::sin(done / sr * 2.0);   // 0.75..1.25 input samples per output sample
            frac += rate * blk; int n = int(frac); frac -= n;
            const float* ip[1] = { in.data() + inPos }; float* op[1] = { out.data() };
            auto b0 = std::chrono::high_resolution_clock::now();
            st.process(ip, n, op, blk);
            auto b1 = std::chrono::high_resolution_clock::now();
            maxBlockMs = std::max(maxBlockMs, std::chrono::duration<double, std::milli>(b1 - b0).count());
            inPos += n; done += blk;
        }
        auto t1 = std::chrono::high_resolution_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        std::printf("preset=%s sr=%.0f audio=%.0fs time=%.0fms rtf=%.4f maxBlock(512)=%.2fms inLat=%d outLat=%d\n", preset ? "cheaper" : "default", sr, s, ms, ms / 1000 / s, maxBlockMs, st.inputLatency(), st.outputLatency());
    }
}
```

## Raw output (Rust, `voxbench.exe`)
```
HalfCpu: 6/12 logical processors; affinity 0x3F; parallel jobs 6
sr,secs,syl_per_s,analyze_guide_ms,analyze_dub_ms,time_map_ms,wsola_ms,process_time_only_ms,process_all_ms,dtw_dir_MB,rtf_time_only,mean_shift_ms,max_shift_ms
48000,10,3,49,49,17,56,216,287,1.0,0.022,25.2,60.0
48000,30,3,201,196,77,226,870,1289,3.0,0.029,21.7,60.0
48000,60,3,374,366,177,636,2552,3992,6.0,0.043,21.3,60.0
48000,180,3,1912,1733,618,2099,7957,10545,18.0,0.044,21.8,60.0
44100,30,3,229,231,136,268,934,1389,3.0,0.031,22.0,60.0
96000,30,3,859,890,121,1403,4682,5679,3.0,0.156,21.7,60.0
48000,30,8,337,314,130,356,1565,2144,3.0,0.052,18.7,40.0
48000,180,8,1572,1510,626,1958,7880,10142,18.0,0.044,18.3,50.0
```
