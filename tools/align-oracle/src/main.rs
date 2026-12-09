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

mod dsp;
mod settings;
use std::sync::atomic::{AtomicBool, AtomicU32};
use std::io::Write;

fn write_wav(path: &str, sr: u32, x: &[f32]) {
    let spec = hound::WavSpec { channels: 1, sample_rate: sr, bits_per_sample: 32, sample_format: hound::SampleFormat::Float };
    let mut w = hound::WavWriter::create(path, spec).unwrap();
    for &v in x { w.write_sample(v).unwrap(); }
    w.finalize().unwrap();
}
fn read_wav(path: &str) -> (u32, Vec<f32>) {
    let mut r = hound::WavReader::open(path).unwrap();
    let sp = r.spec();
    let ch = sp.channels as usize;
    let v: Vec<f32> = match sp.sample_format {
        hound::SampleFormat::Float => r.samples::<f32>().map(|s| s.unwrap()).collect(),
        hound::SampleFormat::Int => { let m = (1i64 << (sp.bits_per_sample - 1)) as f32; r.samples::<i32>().map(|s| s.unwrap() as f32 / m).collect() }
    };
    let mono = v.chunks(ch).map(|f| f.iter().sum::<f32>() / ch as f32).collect();
    (sp.sample_rate, mono)
}
fn run(g: &[f32], d: &[f32], sr: u32) -> dsp::Result {
    let cancel = AtomicBool::new(false); let prog = AtomicU32::new(0);
    dsp::process(g, d, sr, &settings::Settings::default(), &cancel, &prog).unwrap()
}
fn dump(dir: &str, name: &str, sr: u32, g: &[f32], d: &[f32]) {
    std::fs::create_dir_all(dir).unwrap();
    let r = run(g, d, sr);
    write_wav(&format!("{}/{}_guide.wav", dir, name), sr, g);
    write_wav(&format!("{}/{}_dub.wav", dir, name), sr, d);
    write_wav(&format!("{}/{}_aligned.wav", dir, name), sr, &r.output);
    let mut f = std::fs::File::create(format!("{}/{}_map.f32", dir, name)).unwrap();
    for v in &r.map { f.write_all(&v.to_le_bytes()).unwrap(); }
    println!("{} sr={} len={} hop={} map={} mean_shift_ms={:.2} max_shift_ms={:.2}", name, sr, g.len(), r.hop, r.map.len(), r.mean_shift_ms, r.max_shift_ms);
}
fn main() {
    let a: Vec<String> = std::env::args().collect();
    match a.get(1).map(|s| s.as_str()) {
        // align-oracle golden <outdir>: synthetic corpus
        Some("golden") => {
            let dir = a.get(2).expect("outdir");
            for (name, sr, secs, sps) in [("s48_10s", 48000u32, 10.0f32, 3.0f32), ("s44_8s", 44100, 8.0, 5.0), ("s96_6s", 96000, 6.0, 4.0), ("s48_20s_dense", 48000, 20.0, 8.0)] {
                let (g, d) = make(sr, secs, sps);
                dump(dir, name, sr, &g, &d);
            }
        }
        // align-oracle run <guide.wav> <dub.wav> <outdir> <name>: any pair of files
        Some("run") => {
            let (sg, g) = read_wav(&a[2]); let (sd, d) = read_wav(&a[3]);
            assert_eq!(sg, sd, "sample rates differ");
            let n = g.len().min(d.len());
            dump(&a[4], &a[5], sg, &g[..n], &d[..n]);
        }
        _ => eprintln!("usage: align-oracle golden <outdir> | run <guide.wav> <dub.wav> <outdir> <name>"),
    }
}
