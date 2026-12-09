//! All processing settings, and the factory presets (values from the original's preset files).

use serde::{Deserialize, Serialize};

#[derive(Clone, Copy, PartialEq, Eq, Serialize, Deserialize, Debug)]
pub enum PitchRange {
    Default,
    High,
    Low,
}

impl PitchRange {
    pub fn label(self) -> &'static str {
        match self {
            PitchRange::Default => "Normal voice",
            PitchRange::High => "High voice",
            PitchRange::Low => "Low voice",
        }
    }
    /// (lowest, highest) Hz. Default comes from the presets; High/Low are estimated.
    pub fn hz(self) -> (f32, f32) {
        match self {
            PitchRange::Default => (60.0, 850.0),
            PitchRange::High => (150.0, 1100.0),
            PitchRange::Low => (45.0, 450.0),
        }
    }
}

#[derive(Clone, PartialEq, Serialize, Deserialize, Debug)]
#[serde(default)]
pub struct Settings {
    // Time
    pub time_align: bool,
    pub tightness_alignment: f32,
    pub smart_align: bool,
    pub fewer_edits: bool,
    pub use_pitch_in_alignment: bool,
    pub protect_transients: bool,
    pub sensitivity_transients: f32,
    pub max_time_shift: f32,
    // Detection
    pub dub_range: PitchRange,
    pub guide_range: PitchRange,
    // Pitch
    pub pitch_edit: bool,
    pub tightness_pitch: f32,
    pub strength_pitch: f32,
    pub offset_pitch: f32,
    pub tuning_strength: f32,
    pub variation: f32,
    pub filter_length: u32,
    pub formants_editing: bool,
    pub formant_shift: f32,
    // Level
    pub level_edit: bool,
    pub tightness_level: f32,
    pub level_gain_offset: f32,
    pub attack_level: f32,
    pub decay_level: f32,
    pub strength_level: f32,
    pub use_dub_for_average_level: bool,
    // Render
    pub render_quality: u32,
    pub soft_limiting: bool,
}

impl Default for Settings {
    /// "Default Tightest Timing" from the factory presets.
    fn default() -> Self {
        Self {
            time_align: true,
            tightness_alignment: 0.0,
            smart_align: true,
            fewer_edits: false,
            use_pitch_in_alignment: false,
            protect_transients: false,
            sensitivity_transients: 72.0,
            max_time_shift: 5.0,
            dub_range: PitchRange::Default,
            guide_range: PitchRange::Default,
            pitch_edit: false,
            tightness_pitch: 2.0,
            strength_pitch: 100.0,
            offset_pitch: 0.0,
            tuning_strength: 99.871_094,
            variation: 100.0,
            filter_length: 49,
            formants_editing: true,
            formant_shift: 0.0,
            level_edit: false,
            tightness_level: 0.0,
            level_gain_offset: 0.0,
            attack_level: 0.010,
            decay_level: 0.030,
            strength_level: 100.0,
            use_dub_for_average_level: false,
            render_quality: 10,
            soft_limiting: true,
        }
    }
}

pub struct Preset {
    pub folder: &'static str,
    pub name: &'static str,
    pub settings: Settings,
}

pub fn factory_presets() -> Vec<Preset> {
    let base = Settings::default();
    let mk = |tight: f32, fewer: bool, smart: bool, range: PitchRange| Settings {
        tightness_alignment: tight,
        fewer_edits: fewer,
        smart_align: smart,
        dub_range: range,
        ..base.clone()
    };
    let loose = 33.333_336;
    let mut v = vec![
        Preset { folder: "", name: "Default Tightest Timing", settings: mk(0.0, false, true, PitchRange::Default) },
        Preset { folder: "", name: "Tightest Timing", settings: mk(0.0, false, true, PitchRange::Default) },
        Preset { folder: "", name: "Tightest Timing - Fewer Edits", settings: mk(0.0, true, true, PitchRange::Default) },
        Preset { folder: "", name: "Slightly Loose Timing", settings: mk(loose, false, true, PitchRange::Default) },
        Preset { folder: "", name: "Dub With Gaps - Slightly Loose - No Gap Absorb", settings: mk(loose, true, false, PitchRange::Default) },
    ];
    for (folder, r) in [("High Pitch Dub", PitchRange::High), ("Low Pitch Dub", PitchRange::Low)] {
        v.push(Preset { folder, name: "Tightest Timing", settings: mk(0.0, false, true, r) });
        v.push(Preset { folder, name: "Tightest Timing - Fewer Edits", settings: mk(0.0, true, true, r) });
        v.push(Preset { folder, name: "Slightly Loose Timing", settings: mk(loose, false, true, r) });
    }
    v
}
