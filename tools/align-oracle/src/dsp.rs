//! The aligning engine: analysis, time matching, rendering, pitch and level matching.
//! Every algorithm here is our own design; the parameter values come from MECHANICS.md.

use crate::settings::Settings;
use rustfft::{num_complex::Complex, FftPlanner};
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};

pub const BANDS: usize = 24;
const SILENCE_DB: f32 = -50.0;

pub struct Analysis {
    pub hop: usize,
    pub feats: Vec<[f32; BANDS + 1]>,
    pub db: Vec<f32>,
    pub silent: Vec<bool>,
    pub flux: Vec<f32>,
    /// Hz per frame, 0 = unvoiced.
    pub pitch: Vec<f32>,
}

pub fn hop_for(sr: u32) -> usize {
    (sr as usize / 100).max(1)
}

fn hann(n: usize) -> Vec<f32> {
    (0..n).map(|i| 0.5 - 0.5 * (2.0 * std::f32::consts::PI * i as f32 / n as f32).cos()).collect()
}

pub fn analyze(x: &[f32], sr: u32, range: (f32, f32)) -> Analysis {
    let hop = hop_for(sr);
    let win_len = ((sr as f32 * 0.046) as usize).next_power_of_two().max(256);
    let win = hann(win_len);
    let frames = x.len() / hop + 1;
    let mut planner = FftPlanner::<f32>::new();
    let fft = planner.plan_fft_forward(win_len);
    // mel-style triangular bands
    let mel = |f: f32| 2595.0 * (1.0 + f / 700.0).log10();
    let imel = |m: f32| 700.0 * (10f32.powf(m / 2595.0) - 1.0);
    let fmax = (sr as f32 / 2.0).min(8000.0);
    let (m0, m1) = (mel(80.0), mel(fmax));
    let edges: Vec<f32> = (0..BANDS + 2).map(|k| imel(m0 + (m1 - m0) * k as f32 / (BANDS + 1) as f32)).collect();
    let bin_hz = sr as f32 / win_len as f32;

    let mut buf = vec![Complex::new(0.0f32, 0.0); win_len];
    let mut feats = Vec::with_capacity(frames);
    let mut db = Vec::with_capacity(frames);
    let mut flux = Vec::with_capacity(frames);
    let mut prev_mag = vec![0.0f32; win_len / 2];
    let mut mag = vec![0.0f32; win_len / 2];
    for f in 0..frames {
        let c = f * hop;
        let start = c as isize - win_len as isize / 2;
        let mut energy = 0.0f32;
        for i in 0..win_len {
            let k = start + i as isize;
            let s = if k >= 0 && (k as usize) < x.len() { x[k as usize] } else { 0.0 };
            energy += s * s;
            buf[i] = Complex::new(s * win[i], 0.0);
        }
        fft.process(&mut buf);
        let mut fl = 0.0;
        for i in 0..win_len / 2 {
            mag[i] = buf[i].norm();
            fl += (mag[i] - prev_mag[i]).max(0.0);
        }
        std::mem::swap(&mut prev_mag, &mut mag);
        flux.push(fl);
        let mut v = [0.0f32; BANDS + 1];
        for b in 0..BANDS {
            let (lo, mid, hi) = (edges[b], edges[b + 1], edges[b + 2]);
            let mut acc = 0.0;
            let i0 = (lo / bin_hz) as usize;
            let i1 = ((hi / bin_hz) as usize + 1).min(win_len / 2);
            for i in i0..i1 {
                let f = i as f32 * bin_hz;
                let w = if f < mid { (f - lo) / (mid - lo) } else { (hi - f) / (hi - mid) };
                if w > 0.0 {
                    acc += w * prev_mag[i] * prev_mag[i];
                }
            }
            v[b] = (acc + 1e-9).ln();
        }
        let mean = v[..BANDS].iter().sum::<f32>() / BANDS as f32;
        for b in 0..BANDS {
            v[b] -= mean;
        }
        db.push(10.0 * (energy / win_len as f32 + 1e-12).log10());
        feats.push(v);
    }
    let peak = db.iter().cloned().fold(-200.0f32, f32::max);
    let silent: Vec<bool> = db.iter().map(|&d| d < peak + SILENCE_DB).collect();
    for (f, v) in feats.iter_mut().enumerate() {
        if silent[f] {
            *v = [0.0; BANDS + 1];
            v[BANDS] = -6.0;
        } else {
            // loudness relative to the file's peak, scaled to sit beside the spectral shape
            for b in 0..BANDS {
                v[b] *= 0.5;
            }
            v[BANDS] = ((db[f] - peak) / 8.0).max(-6.0);
        }
    }
    let pitch = yin_track(x, sr, hop, frames, range, &silent);
    Analysis { hop, feats, db, silent, flux, pitch }
}

/// YIN pitch detection on a 4× decimated copy (threshold 0.15).
fn yin_track(x: &[f32], sr: u32, hop: usize, frames: usize, range: (f32, f32), silent: &[bool]) -> Vec<f32> {
    let dec = 4usize;
    let dsr = sr as f32 / dec as f32;
    // simple low-pass + decimate
    let y: Vec<f32> = x.chunks(dec).map(|c| c.iter().sum::<f32>() / c.len() as f32).collect();
    let max_lag = ((dsr / range.0) as usize).max(4);
    let min_lag = ((dsr / range.1) as usize).max(2);
    let w = max_lag;
    let mut d = vec![0.0f32; max_lag + 1];
    let mut out = vec![0.0f32; frames];
    for f in 0..frames {
        if silent[f] {
            continue;
        }
        let c = f * hop / dec;
        if c < w / 2 || c + w / 2 + max_lag + 1 >= y.len() {
            continue;
        }
        let s = c - w / 2;
        for tau in 1..=max_lag {
            let mut acc = 0.0;
            for i in 0..w {
                let a = y[s + i] - y[s + i + tau];
                acc += a * a;
            }
            d[tau] = acc;
        }
        // cumulative mean normalised difference
        let mut run = 0.0;
        let mut best = 0usize;
        let mut cmnd = vec![1.0f32; max_lag + 1];
        for tau in 1..=max_lag {
            run += d[tau];
            cmnd[tau] = if run > 0.0 { d[tau] * tau as f32 / run } else { 1.0 };
        }
        for tau in min_lag..max_lag {
            if cmnd[tau] < 0.15 {
                let mut t = tau;
                while t + 1 < max_lag && cmnd[t + 1] < cmnd[t] {
                    t += 1;
                }
                best = t;
                break;
            }
        }
        if best == 0 {
            continue;
        }
        let (a, b, cc) = (cmnd[best - 1], cmnd[best], cmnd[(best + 1).min(max_lag)]);
        let den = a - 2.0 * b + cc;
        let shift = if den.abs() > 1e-9 { 0.5 * (a - cc) / den } else { 0.0 };
        let lag = best as f32 + shift.clamp(-1.0, 1.0);
        out[f] = dsr / lag;
    }
    // remove isolated blips
    let src = out.clone();
    for f in 1..frames.saturating_sub(1) {
        if src[f] > 0.0 && src[f - 1] == 0.0 && src[f + 1] == 0.0 {
            out[f] = 0.0;
        }
    }
    out
}

pub fn onsets(a: &Analysis, sensitivity: f32) -> Vec<usize> {
    let n = a.flux.len();
    if n < 3 {
        return vec![];
    }
    let voiced: Vec<f32> = a.flux.iter().zip(&a.silent).filter(|(_, s)| !**s).map(|(f, _)| *f).collect();
    if voiced.is_empty() {
        return vec![];
    }
    let mean = voiced.iter().sum::<f32>() / voiced.len() as f32;
    let thresh = mean * (1.0 + (100.0 - sensitivity) / 25.0);
    let mut out = Vec::new();
    let mut last = 0usize;
    for f in 1..n - 1 {
        if a.flux[f] > thresh && a.flux[f] >= a.flux[f - 1] && a.flux[f] >= a.flux[f + 1] && (out.is_empty() || f - last > 5) {
            out.push(f);
            last = f;
        }
    }
    out
}

fn moving_average(v: &[f32], w: usize) -> Vec<f32> {
    if w <= 1 || v.is_empty() {
        return v.to_vec();
    }
    let h = w / 2;
    let mut pre = vec![0.0f64; v.len() + 1];
    for i in 0..v.len() {
        pre[i + 1] = pre[i] + v[i] as f64;
    }
    (0..v.len())
        .map(|i| {
            let a = i.saturating_sub(h);
            let b = (i + h + 1).min(v.len());
            ((pre[b] - pre[a]) / (b - a) as f64) as f32
        })
        .collect()
}

fn cost(a: &[f32; BANDS + 1], b: &[f32; BANDS + 1]) -> f32 {
    let mut s = 0.0;
    for k in 0..=BANDS {
        let d = a[k] - b[k];
        s += d * d;
    }
    s.sqrt()
}

/// Banded dynamic time warping. Returns, for every guide frame, the matching dub frame.
pub fn time_map(g: &Analysis, d: &Analysis, s: &Settings, cancel: &AtomicBool, progress: &AtomicU32) -> Option<Vec<f32>> {
    let (ng, nd) = (g.feats.len(), d.feats.len());
    if !s.time_align || ng < 2 || nd < 2 {
        return Some((0..ng).map(|j| (j as f32).min(nd as f32 - 1.0)).collect());
    }
    let ratio = nd as f32 / ng as f32;
    let diff = (nd as isize - ng as isize).unsigned_abs();
    let mut band = ((s.max_time_shift * 100.0) as usize).max(10).max(diff + 10);
    let cap = 40_000_000 / ng.max(1) / 2;
    band = band.min(cap.max(10));
    let width = 2 * band + 1;
    let lo = |j: usize| (j as f32 * ratio) as isize - band as isize;
    let inf = f32::INFINITY;
    let mut prev = vec![inf; width];
    let mut cur = vec![inf; width];
    let mut dir = vec![0u8; ng * width];
    let pitch_cost = |j: usize, i: usize| -> f32 {
        if !s.use_pitch_in_alignment {
            return 0.0;
        }
        let (a, b) = (g.pitch[j], d.pitch[i]);
        if a > 0.0 && b > 0.0 {
            let c = 12.0 * (a / b).log2();
            let c = c - 12.0 * (c / 12.0).round();
            (c.abs() / 6.0).min(1.0)
        } else {
            0.0
        }
    };
    for j in 0..ng {
        if j % 64 == 0 {
            if cancel.load(Ordering::Relaxed) {
                return None;
            }
            progress.store((j * 600 / ng) as u32, Ordering::Relaxed);
        }
        let l = lo(j);
        let lp = if j > 0 { lo(j - 1) } else { 0 };
        for k in 0..width {
            cur[k] = inf;
            let i = l + k as isize;
            if i < 0 || i >= nd as isize {
                continue;
            }
            let i = i as usize;
            let c = cost(&g.feats[j], &d.feats[i]) + pitch_cost(j, i);
            let voiced = !g.silent[j] && !d.silent[i];
            let w = if s.smart_align && voiced { 1.3 } else { 1.0 };
            if j == 0 && i == 0 {
                cur[k] = c;
                continue;
            }
            let mut best = inf;
            let mut bd = 0u8;
            if j > 0 {
                // diagonal (j-1, i-1)
                let kp = (i as isize - 1) - lp;
                if kp >= 0 && (kp as usize) < width && prev[kp as usize] + c < best {
                    best = prev[kp as usize] + c;
                    bd = 1;
                }
                // guide advances, dub holds (j-1, i)
                let kp = i as isize - lp;
                if kp >= 0 && (kp as usize) < width && prev[kp as usize] + c * w < best {
                    best = prev[kp as usize] + c * w;
                    bd = 2;
                }
            }
            // dub advances, guide holds (j, i-1)
            if k > 0 && cur[k - 1] + c * w < best {
                best = cur[k - 1] + c * w;
                bd = 3;
            }
            cur[k] = best;
            dir[j * width + k] = bd;
        }
        std::mem::swap(&mut prev, &mut cur);
    }
    // backtrack from the end (or the nearest reachable cell)
    let mut j = ng - 1;
    let l = lo(j);
    let mut k = ((nd as isize - 1) - l).clamp(0, width as isize - 1) as usize;
    if !prev[k].is_finite() {
        k = (0..width).filter(|&k| prev[k].is_finite()).min_by_key(|&kk| (kk as isize - k as isize).abs())?;
    }
    let mut sum = vec![0.0f32; ng];
    let mut cnt = vec![0u32; ng];
    loop {
        let i = lo(j) + k as isize;
        sum[j] += i as f32;
        cnt[j] += 1;
        match dir[j * width + k] {
            1 => {
                if j == 0 {
                    break;
                }
                let ni = i - 1;
                j -= 1;
                k = (ni - lo(j)) as usize;
            }
            2 => {
                if j == 0 {
                    break;
                }
                j -= 1;
                k = (i - lo(j)) as usize;
            }
            3 => k -= 1,
            _ => break,
        }
    }
    let mut map: Vec<f32> = (0..ng).map(|j| if cnt[j] > 0 { sum[j] / cnt[j] as f32 } else { j as f32 * ratio }).collect();

    // Tightness: smooth the offset (dub frame minus guide frame)
    let mut win = 1 + (s.tightness_alignment * 0.6) as usize;
    if s.fewer_edits {
        win += 8;
    }
    let off: Vec<f32> = map.iter().enumerate().map(|(j, &m)| m - j as f32).collect();
    let off = moving_average(&off, win);
    for j in 0..ng {
        map[j] = j as f32 + off[j];
    }
    // Protect transients: slope 1 for 30 ms after each dub onset
    if s.protect_transients {
        for o in onsets(d, s.sensitivity_transients) {
            if let Some(j) = map.iter().position(|&m| m >= o as f32) {
                let base = map[j];
                for kk in 1..=3 {
                    if j + kk < ng {
                        map[j + kk] = base + kk as f32;
                    }
                }
            }
        }
    }
    // monotonic, slope 0.25..4, inside the dub
    map[0] = map[0].clamp(0.0, nd as f32 - 1.0);
    for j in 1..ng {
        map[j] = map[j].clamp(map[j - 1] + 0.25, map[j - 1] + 4.0).min(nd as f32 - 1.0);
    }
    Some(map)
}

/// WSOLA render: output sample t plays dub sample `map(t)`.
pub fn wsola(x: &[f32], map: &[f32], hop: usize, out_len: usize, sr: u32, quality: u32, cancel: &AtomicBool, progress: &AtomicU32) -> Option<Vec<f32>> {
    let n = ((sr as f32 * 0.023) as usize).next_power_of_two().max(128);
    let hs = n / 2;
    let win = hann(n);
    let tol = ((quality.max(1) as f32 * 25.0) * sr as f32 / 44100.0) as isize;
    let mut out = vec![0.0f32; out_len + n];
    let at = |p: isize| -> f32 { if p >= 0 && (p as usize) < x.len() { x[p as usize] } else { 0.0 } };
    let src_pos = |t: usize| -> f32 {
        let f = t as f32 / hop as f32;
        let k = f as usize;
        if k + 1 >= map.len() {
            return *map.last().unwrap_or(&0.0) * hop as f32 + (f - (map.len() - 1) as f32).max(0.0) * hop as f32;
        }
        let fr = f - k as f32;
        (map[k] + (map[k + 1] - map[k]) * fr) * hop as f32
    };
    let mut prev: Option<isize> = None;
    let frames = out_len / hs + 1;
    for fi in 0..frames {
        if fi % 256 == 0 {
            if cancel.load(Ordering::Relaxed) {
                return None;
            }
            progress.store(600 + (fi * 250 / frames) as u32, Ordering::Relaxed);
        }
        let t = fi * hs;
        let p = src_pos(t + n / 2) as isize - n as isize / 2;
        let mut chosen = p;
        if let Some(pv) = prev {
            let nat = pv + hs as isize;
            let e_nat: f32 = (0..n).step_by(4).map(|i| at(nat + i as isize).powi(2)).sum();
            if (nat - p).abs() <= tol {
                // the natural continuation is in range; search around the nominal spot
            }
            if e_nat > 1e-7 {
                let mut best = f32::MIN;
                let mut d = -tol;
                while d <= tol {
                    let c = p + d;
                    let mut dot = 0.0;
                    let mut e = 1e-9;
                    let mut i = 0;
                    while i < n {
                        let a = at(c + i as isize);
                        dot += a * at(nat + i as isize);
                        e += a * a;
                        i += 4;
                    }
                    let score = dot / e.sqrt();
                    if score > best {
                        best = score;
                        chosen = c;
                    }
                    d += 2;
                }
            }
        }
        prev = Some(chosen);
        for i in 0..n {
            if t + i < out.len() {
                out[t + i] += at(chosen + i as isize) * win[i];
            }
        }
    }
    out.truncate(out_len);
    Some(out)
}

fn cents(f: f32) -> f32 {
    1200.0 * (f / 440.0).log2() + 6900.0
}

/// Per-frame pitch ratio that moves the dub towards the guide.
pub fn pitch_ratios(g: &[f32], dpitch: &[f32], s: &Settings) -> Vec<f32> {
    let n = g.len().min(dpitch.len());
    let gc: Vec<f32> = g.iter().map(|&f| if f > 0.0 { cents(f) } else { 0.0 }).collect();
    // smoothed guide contour over voiced frames
    let fl = s.filter_length.max(1) as usize;
    let mut gs = vec![0.0f32; n];
    for j in 0..n {
        if gc[j] == 0.0 {
            continue;
        }
        let a = j.saturating_sub(fl / 2);
        let b = (j + fl / 2 + 1).min(n);
        let (mut sum, mut c) = (0.0, 0);
        for k in a..b {
            if gc[k] != 0.0 {
                sum += gc[k];
                c += 1;
            }
        }
        gs[j] = sum / c as f32;
    }
    let mut corr = vec![0.0f32; n];
    for j in 0..n {
        if gc[j] == 0.0 || dpitch[j] <= 0.0 {
            continue;
        }
        let target = gs[j] + s.variation / 100.0 * (gc[j] - gs[j]) + s.offset_pitch;
        let mut c = target - cents(dpitch[j]);
        c -= 1200.0 * (c / 1200.0).round();
        corr[j] = c * s.strength_pitch / 100.0 * s.tuning_strength / 100.0;
    }
    let w = ((10.0 - s.tightness_pitch.clamp(0.0, 10.0)) * 1.5 + 1.0) as usize;
    let corr = moving_average(&corr, w);
    corr.iter().map(|c| 2f32.powf(c / 1200.0)).collect()
}

/// TD-PSOLA pitch shift with a per-frame ratio; formants stay unless asked to move.
pub fn psola(y: &[f32], sr: u32, hop: usize, pitch: &[f32], ratio: &[f32], s: &Settings) -> Vec<f32> {
    let len = y.len();
    let frame_of = |t: usize| (t / hop).min(pitch.len().saturating_sub(1));
    let period = |t: usize| -> f32 {
        let f = pitch.get(frame_of(t)).cloned().unwrap_or(0.0);
        if f > 0.0 { sr as f32 / f } else { sr as f32 * 0.01 }
    };
    // analysis marks
    let mut marks = Vec::new();
    let mut a = 0usize;
    while a < len {
        marks.push(a);
        let t = period(a);
        let mut next = a + t.max(2.0) as usize;
        if pitch.get(frame_of(a)).cloned().unwrap_or(0.0) > 0.0 {
            let q = (t / 4.0) as usize;
            let lo = next.saturating_sub(q).max(a + (t / 2.0) as usize);
            let hi = (next + q).min(len.saturating_sub(1));
            if lo < hi {
                next = (lo..hi).max_by(|&p, &q2| y[p].partial_cmp(&y[q2]).unwrap_or(std::cmp::Ordering::Equal)).unwrap_or(next);
            }
        }
        a = next.max(a + 1);
    }
    let mut out = vec![0.0f32; len];
    let mut wsum = vec![0.0f32; len];
    let mut ts = 0.0f32;
    let mut mi = 0usize;
    while (ts as usize) < len {
        let t = ts as usize;
        while mi + 1 < marks.len() && (marks[mi + 1] as isize - t as isize).abs() <= (marks[mi] as isize - t as isize).abs() {
            mi += 1;
        }
        let ta = marks[mi] as f32;
        let fr = frame_of(t);
        let voiced = pitch.get(fr).cloned().unwrap_or(0.0) > 0.0;
        let r = if voiced { ratio.get(fr).cloned().unwrap_or(1.0) } else { 1.0 };
        let tp = period(marks[mi]);
        let mut phi = 2f32.powf(s.formant_shift / 12.0);
        if !s.formants_editing {
            phi *= r;
        }
        let half = (tp / phi).max(2.0);
        let gl = (2.0 * half) as isize;
        for i in 0..gl {
            let o = t as isize - half as isize + i;
            if o < 0 || o >= len as isize {
                continue;
            }
            let w = 0.5 - 0.5 * (2.0 * std::f32::consts::PI * i as f32 / gl as f32).cos();
            let src = ta + (i as f32 - half) * phi;
            let k = src.floor();
            if k < 0.0 || k as usize + 1 >= len {
                continue;
            }
            let f = src - k;
            let v = y[k as usize] * (1.0 - f) + y[k as usize + 1] * f;
            out[o as usize] += v * w;
            wsum[o as usize] += w;
        }
        ts += (tp / r).max(1.0);
    }
    for i in 0..len {
        out[i] = if wsum[i] > 0.05 { out[i] / wsum[i] } else { y[i] * (wsum[i] / 0.05) };
    }
    out
}

fn envelope_db(x: &[f32], sr: u32, hop: usize, frames: usize, attack: f32, decay: f32) -> Vec<f32> {
    let ac = (-1.0 / (attack.max(0.0005) * sr as f32)).exp();
    let dc = (-1.0 / (decay.max(0.0005) * sr as f32)).exp();
    let mut e = 0.0f32;
    let mut out = vec![-120.0f32; frames];
    for (i, &s) in x.iter().enumerate() {
        let a = s.abs();
        e = if a > e { ac * e + (1.0 - ac) * a } else { dc * e + (1.0 - dc) * a };
        let f = i / hop;
        if f < frames {
            out[f] = out[f].max(20.0 * (e + 1e-9).log10());
        }
    }
    out
}

pub fn level_gain(guide: &[f32], y: &[f32], sr: u32, hop: usize, s: &Settings) -> Vec<f32> {
    let frames = guide.len().max(y.len()) / hop + 1;
    let g = envelope_db(guide, sr, hop, frames, s.attack_level, s.decay_level);
    let d = envelope_db(y, sr, hop, frames, s.attack_level, s.decay_level);
    let mut gain = vec![0.0f32; frames];
    let mut voiced = Vec::new();
    for j in 0..frames {
        if d[j] < -60.0 {
            continue;
        }
        let gg = g[j].max(-70.0);
        gain[j] = ((gg - d[j]) * s.strength_level / 100.0).clamp(-30.0, 30.0);
        if g[j] > -50.0 {
            voiced.push(gain[j]);
        }
    }
    if s.use_dub_for_average_level && !voiced.is_empty() {
        let m = voiced.iter().sum::<f32>() / voiced.len() as f32;
        for v in gain.iter_mut() {
            *v -= m;
        }
    }
    let w = 1 + (s.tightness_level * 0.3) as usize;
    moving_average(&gain, w).iter().map(|v| v + s.level_gain_offset).collect()
}

pub struct Result {
    pub output: Vec<f32>,
    pub map: Vec<f32>,
    pub guide_pitch: Vec<f32>,
    pub dub_pitch: Vec<f32>,
    pub out_pitch: Vec<f32>,
    pub level_db: Vec<f32>,
    pub hop: usize,
    pub mean_shift_ms: f32,
    pub max_shift_ms: f32,
}

pub fn process(guide: &[f32], dub: &[f32], sr: u32, s: &Settings, cancel: &AtomicBool, progress: &AtomicU32) -> Option<Result> {
    let ga = analyze(guide, sr, s.guide_range.hz());
    if cancel.load(Ordering::Relaxed) {
        return None;
    }
    let da = analyze(dub, sr, s.dub_range.hz());
    progress.store(50, Ordering::Relaxed);
    let hop = ga.hop;
    let map = time_map(&ga, &da, s, cancel, progress)?;
    let mut y = wsola(dub, &map, hop, guide.len(), sr, s.render_quality, cancel, progress)?;
    let mut out_pitch;
    if s.pitch_edit {
        progress.store(870, Ordering::Relaxed);
        let ya = analyze(&y, sr, s.dub_range.hz());
        let ratios = pitch_ratios(&ga.pitch, &ya.pitch, s);
        y = psola(&y, sr, hop, &ya.pitch, &ratios, s);
    }
    if cancel.load(Ordering::Relaxed) {
        return None;
    }
    let mut level_db = Vec::new();
    if s.level_edit {
        progress.store(930, Ordering::Relaxed);
        level_db = level_gain(guide, &y, sr, hop, s);
        for (i, v) in y.iter_mut().enumerate() {
            let f = i as f32 / hop as f32;
            let k = (f as usize).min(level_db.len() - 1);
            let k2 = (k + 1).min(level_db.len() - 1);
            let db = level_db[k] + (level_db[k2] - level_db[k]) * (f - k as f32);
            *v *= 10f32.powf(db / 20.0);
        }
    }
    if s.soft_limiting {
        for v in y.iter_mut() {
            let a = v.abs();
            if a > 0.9 {
                *v = v.signum() * (0.9 + 0.1 * ((a - 0.9) / 0.1).tanh());
            }
        }
    }
    progress.store(970, Ordering::Relaxed);
    out_pitch = analyze(&y, sr, s.dub_range.hz()).pitch;
    out_pitch.truncate(ga.pitch.len());
    let shifts: Vec<f32> = map.iter().enumerate().filter(|(j, _)| !ga.silent[*j]).map(|(j, &m)| (m - j as f32).abs() * 10.0).collect();
    let mean_shift_ms = if shifts.is_empty() { 0.0 } else { shifts.iter().sum::<f32>() / shifts.len() as f32 };
    let max_shift_ms = shifts.iter().cloned().fold(0.0, f32::max);
    progress.store(1000, Ordering::Relaxed);
    Some(Result { output: y, map, guide_pitch: ga.pitch, dub_pitch: da.pitch, out_pitch, level_db, hop, mean_shift_ms, max_shift_ms })
}
