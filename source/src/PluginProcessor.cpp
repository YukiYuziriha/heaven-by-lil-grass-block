#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ProcessorRoutingState.h"
#include "Vst3SpatialEqAutomation.h"
#include <bit>
#include <map>

namespace vocalstack {
namespace {
using State = juce::AudioProcessorValueTreeState;
constexpr auto stateType = "VocalStack";
constexpr auto themeProperty = "flash";
constexpr auto sidechainBlendRoutingProperty = "sidechainBlendRouting";
constexpr auto autoLevelNodeTypeProperty = "autoLevelNodeType";

// JUCE AudioParameterInt supplies integer snapping/step counts, but inherits
// isDiscrete() == false. Quality is explicitly stepped host automation.
class DiscreteAudioParameterInt final : public juce::AudioParameterInt {
public:
    using juce::AudioParameterInt::AudioParameterInt;
    bool isDiscrete() const override { return true; }
};

// Preserve the three released host-normalized shape positions (0, .5, 1).
// APVTS still stores ordinal 0..6 in state, and the inspector orders by ordinal.
class SpatialEqShapeParameter final : public juce::AudioParameterFloat {
    static constexpr std::array<int, 7> ordinalAtHostStep{0, 3, 4, 1, 5, 6, 2};
    static int ordinal(float value) noexcept { return std::clamp(int(std::lround(value)), 0, 6); }
    static juce::NormalisableRange<float> range() {
        return {0, 6,
            [](float, float, float n) { return float(ordinalAtHostStep[size_t(ordinal(n * 6))]); },
            [](float, float, float raw) {
                const auto step = std::find(ordinalAtHostStep.begin(), ordinalAtHostStep.end(), ordinal(raw));
                return float(step - ordinalAtHostStep.begin()) / 6.f;
            }, [](float, float, float raw) { return float(ordinal(raw)); }};
    }
public:
    SpatialEqShapeParameter(const juce::ParameterID& id, const juce::String& name)
        : juce::AudioParameterFloat(id, name, range(), 0.f, juce::AudioParameterFloatAttributes{}
            .withStringFromValueFunction([](float value, int) { return processorRouting::spatialEqShapeNames[ordinal(value)]; })
            .withValueFromStringFunction([](const juce::String& text) {
                const auto& names = processorRouting::spatialEqShapeNames;
                const int match = names.indexOf(text.trim(), true);
                return float(match >= 0 ? match : ordinal(text.getFloatValue()));
            })) {}
    bool isDiscrete() const override { return true; }
    int getNumSteps() const override { return int(ordinalAtHostStep.size()); }
};

// Append-only wave parameters are bridged here rather than changing the legacy
// 49-field tone layout (its indices are part of host/session compatibility).
void boundProcessorTone(RoutingNode& node) {
    const auto shape = node.waveshaper.shape;
    processorRouting::boundToneSettings(node);
    node.waveshaper.shape = std::clamp(shape, 0, 18);
    node.waveshaper.shapeAmount = processorRouting::bounded(node.waveshaper.shapeAmount, 0, 1, 0.5f);
    node.waveshaper.quality = std::clamp(node.waveshaper.quality, 0, 2);
}
auto processorToneValues(const RoutingNode& node) {
    auto result = processorRouting::toneValues(node);
    result[2] = float(std::clamp(node.waveshaper.shape, 0, 2));
    return result;
}
juce::ValueTree encodeProcessorGraph(const Graph& graph, const char* type) {
    auto result = processorRouting::encode(graph, type);
    result.setProperty(sidechainBlendRoutingProperty, true, nullptr);
    for (auto child : result) {
        if (!child.hasType("Node")) continue;
        for (const auto& node : graph.nodes) if (juce::int64(node.id) == juce::int64(child["id"])) {
            auto wave = child.getChildWithName("Waveshaper");
            wave.setProperty("raw", node.waveshaper.raw, nullptr);
            wave.setProperty("shapeAmount", node.waveshaper.shapeAmount, nullptr);
            wave.setProperty("quality", node.waveshaper.quality, nullptr);
        }
    }
    return result;
}
bool decodeProcessorGraph(const juce::ValueTree& tree, Graph& graph) {
    if (!processorRouting::decode(tree, graph)) return false;
    for (auto& node : graph.nodes) for (const auto child : tree) {
        if (!child.hasType("Node") || juce::int64(node.id) != juce::int64(child["id"])) continue;
        const auto wave = child.getChildWithName("Waveshaper");
        node.waveshaper.shape = int(wave.getProperty("shape", 0));
        node.waveshaper.raw = wave.getProperty("raw", false);
        node.waveshaper.shapeAmount = wave.getProperty("shapeAmount", 0.5f);
        node.waveshaper.quality = int(wave.getProperty("quality", 0));
        boundProcessorTone(node);
    }
    return true;
}
}

juce::String toneParameterId(size_t slot, const char* field) {
    if (slot == 0 || slot > 15 || field == nullptr) return {};
    if (std::string_view(field) == "WaveRaw") return parameterIds[waveExtraParameterStart + (slot - 1) * 2];
    if (std::string_view(field) == "WaveShapeAmount") return parameterIds[waveExtraParameterStart + (slot - 1) * 2 + 1];
    if (std::string_view(field) == "WaveQuality") return parameterIds[waveQualityParameterStart + slot - 1];
    if (std::string_view(field) == "WaveLevelMatch") return parameterIds[waveLevelMatchParameterStart + slot - 1];
    if (std::string_view(field) == "WaveAlgorithm") return parameterIds[waveAlgorithmParameterStart + slot - 1];
    for (size_t f = 0; f < toneParameterFields.size(); ++f)
        if (std::string_view(field) == toneParameterFields[f])
            return parameterIds[toneParameterIndex(slot, f)];
    return {};
}

juce::String eqBandParameterId(size_t slot, size_t band, const char* field) {
    if (slot == 0 || slot > 15 || band >= 8 || field == nullptr) return {};
    for (size_t f = 0; f < eqBandParameterFields.size(); ++f)
        if (std::string_view(field) == eqBandParameterFields[f])
            return parameterIds[toneParameterIndex(slot, 9 + band * 5 + f)];
    return {};
}

Processor::Processor(juce::File alignReferenceStorage)
    : AudioProcessor(BusesProperties()
        .withInput("Vocal In", juce::AudioChannelSet::stereo(), true)
                .withInput("Sidechain", juce::AudioChannelSet::stereo(), false)
        .withOutput("Stack Out", juce::AudioChannelSet::stereo(), true)
        .withOutput("Out 2", juce::AudioChannelSet::stereo(), true)
        .withOutput("Out 3", juce::AudioChannelSet::stereo(), true)),
      parameters(*this, nullptr, stateType, makeParameters()),
      alignReference(align, [this] { updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true)); },
                     std::move(alignReferenceStorage), [this](size_t slot) { activateRecordedVoice(slot); },
                     [this] { return alignTuneSnapshot(); }) {
    engine.setFxMonitor(&fxMonitor);

    for (size_t i = 0; i < values.size(); ++i) {
        values[i] = parameters.getRawParameterValue(parameterIds[i]);
        rangedParameters[i] = parameters.getParameter(parameterIds[i]);
        // Cache off audio. Legacy integer parameters retain their original host
        // metadata, but still need Schmitt/dwell protection in modulation.
        steppedParameters[i] = rangedParameters[i]->isDiscrete()
            || dynamic_cast<juce::AudioParameterInt*>(rangedParameters[i]) != nullptr;
        const auto initial = values[i]->load();
        snapshotBase[i].store(initial);
        snapshotEffective[i].store(initial);
    }
    for (size_t i = 10; i < 94; ++i)
        if (i < 43 || i >= 46) parameters.addParameterListener(parameterIds[i], this);
    startTimerHz(10);
}

Processor::~Processor() {
    stopTimer();
    alignPlaybackGeneration.fetch_add(1, std::memory_order_relaxed);
    alignPlaybackWorker.removeAllJobs(true, -1);
    for (size_t i = 10; i < 94; ++i)
        if (i < 43 || i >= 46) parameters.removeParameterListener(parameterIds[i], this);
}

void Processor::parameterChanged(const juce::String& id, float value) {
    // May run on the audio thread: record intent only, never mutate other params.
    if (id.startsWith("voice") || (id == "advancedOn" && value >= 0.5f))
        advancedInitialized.store(true, std::memory_order_relaxed);
}

State::ParameterLayout Processor::makeParameters() {
    State::ParameterLayout layout;
    const auto percentText = [](float value, int) { return juce::String(juce::roundToInt(value)) + " %"; };
    const auto formantText = [](float value, int) {
        return (value > 0 ? "+" : "") + juce::String(value, 1) + " st";
    };
    auto percent = [&](int index, const char* name, float initial, int versionHint = 1) {
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{parameterIds[index], versionHint}, name,
            juce::NormalisableRange<float>{0.0f, 100.0f, 1.0f}, initial,
            juce::AudioParameterFloatAttributes{}.withLabel("%").withStringFromValueFunction(percentText)));
    };
    percent(0, "Leveler", 50);
    percent(1, "Mix", 35); // UI label is Lead / Stack; preserve host metadata.
    percent(2, "Human", 35);
    percent(3, "Width", 65);
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{parameterIds[4], 1}, "Formant",
        juce::NormalisableRange<float>{-24.0f, 24.0f, 0.1f}, 0.0f,
        juce::AudioParameterFloatAttributes{}.withLabel("st").withStringFromValueFunction(formantText)));
    const std::array<const char*, 4> names{"Leveler Active", "Doubler Active", "Formant Active", "Bypass"};
    for (size_t i = 0; i < names.size(); ++i)
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{parameterIds[i + 5], 1}, names[i], false));
    layout.add(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{"outputGain", 1}, "Output",
        juce::NormalisableRange<float>{-24.0f, 12.0f, 0.1f}, 0.0f,
        juce::AudioParameterFloatAttributes{}.withLabel("dB").withStringFromValueFunction(
            [](float value, int) { return (value > 0 ? "+" : "") + juce::String(value, 1) + " dB"; })));
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{parameterIds[10], 1}, "Advanced Doubler", false));
    const auto baseline = basicVoiceSettings(0.35f);
    const std::array<const char*, 7> fields{"Gain", "Pan", "Delay", "Detune", "Formant", "Depth", "Rate"};
    const std::array<const char*, 7> units{"dB", "", "ms", "ct", "st", "x", "Hz"};
    const std::array<float, 7> minimum{-60, -1, 0, -100, -24, 0, 0};
    const std::array<float, 7> maximum{12, 1, 100, 100, 24, 2, 8};
    const std::array<float, 7> interval{0.1f, 0.01f, 0.1f, 0.01f, 0.0001f, 0.01f, 0.01f};
    const auto addVoiceParameters = [&](size_t v) {
        const auto& voice = baseline[v];
        const auto name = "Voice " + juce::String(static_cast<int>(v + 1)) + " ";
        const size_t index = voiceParameterIndex(v, 0);
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{parameterIds[index], 1}, name + "Active", voice.enabled));
        const std::array<float, 7> initial{voice.gainDb, voice.pan, voice.delayMs, voice.detuneCents,
                                          voice.formantSemitones, voice.depth, voice.rateHz};
        for (size_t f = 0; f < fields.size(); ++f)
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{parameterIds[index + 1 + f], 1}, name + fields[f],
                juce::NormalisableRange<float>{minimum[f], maximum[f], interval[f]}, initial[f],
                juce::AudioParameterFloatAttributes{}.withLabel(units[f])));
    };
    for (size_t v = 0; v < 4; ++v) addVoiceParameters(v);
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID{parameterIds[43], 1}, "Chorale Active", false));
    percent(44, "Chorale Mix", 25);
    percent(45, "Chorale Motion", 35);
    for (size_t v = 4; v < 8; ++v) addVoiceParameters(v);
    for (size_t v = 0; v < 8; ++v)
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{voicePitchParameterId(v), 1}, "Voice " + juce::String(int(v + 1)) + " Pitch",
            juce::NormalisableRange<float>{-36.0f, 36.0f, 0.01f}, 0.0f,
            juce::AudioParameterFloatAttributes{}.withLabel("st")));
    for (size_t v = 0; v < 8; ++v)
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{voicePresentParameterId(v), 1}, "Voice " + juce::String(int(v + 1)) + " Present", v < 2));
    for (size_t slot = 1; slot < 16; ++slot) {
        const auto name = "FX " + juce::String(int(slot)) + " ";
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{fxParameterId(slot, size_t(0)), 1}, name + "Active", true));
        percent(int(94 + (slot - 1) * 3 + 1), (name + "Mix").toRawUTF8(), 25);
        percent(int(94 + (slot - 1) * 3 + 2), (name + "Chorale Motion").toRawUTF8(), 35);
    }
    constexpr std::array<float, 8> frequencies{60, 120, 250, 500, 1000, 2500, 6000, 12000};
    for (size_t slot = 1; slot < 16; ++slot) {
        const auto name = "FX " + juce::String(int(slot)) + " ";
        const auto base = toneParameterIndex(slot, 0);
        const auto addFloat = [&](size_t field, const juce::String& title, float low, float high,
                                  float initial, const char* unit, bool logarithmic = false) {
            juce::NormalisableRange<float> range{low, high};
            if (logarithmic) range.setSkewForCentre(std::sqrt(low * high));
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{parameterIds[base + field], 1}, name + title, range, initial,
                juce::AudioParameterFloatAttributes{}.withLabel(unit)));
        };
        const auto addInt = [&](size_t field, const juce::String& title, int low, int high, int initial) {
            layout.add(std::make_unique<juce::AudioParameterInt>(
                juce::ParameterID{parameterIds[base + field], 1}, name + title, low, high, initial));
        };
        const auto addBool = [&](size_t field, const juce::String& title) {
            layout.add(std::make_unique<juce::AudioParameterBool>(
                juce::ParameterID{parameterIds[base + field], 1}, name + title, false));
        };
        addFloat(0, "Wave Drive", 0, 36, 0, "dB");
        addFloat(1, "Wave Output", -24, 12, 0, "dB");
        addInt(2, "Wave Shape", 0, 2, 0); // Preserve legacy normalized automation.
        addFloat(3, "EQ Shift", -24, 24, 0, "st");
        addFloat(4, "EQ Gain", -24, 24, 0, "dB");
        addBool(5, "EQ Adaptive Q");
        addInt(6, "Band Count", 2, 3, 3);
        addFloat(7, "Crossover Low", 20, 20000, 250, "Hz", true);
        addFloat(8, "Crossover High", 20, 20000, 4000, "Hz", true);
        for (size_t b = 0; b < 8; ++b) {
            const auto bandName = "EQ Band " + juce::String(int(b + 1)) + " ";
            const auto field = 9 + b * 5;
            addBool(field, bandName + "Active");
            addFloat(field + 1, bandName + "Frequency", 20, 20000, frequencies[b], "Hz", true);
            addFloat(field + 2, bandName + "Gain", -24, 24, 0, "dB");
            addFloat(field + 3, bandName + "Q", 0.1f, 18, 0.707f, "");
            addInt(field + 4, bandName + "Mode", 0, 13, 0);
        }
    }
    percent(int(globalMixParameterIndex), "Global Mix", 100);
    const auto addVoiceCard = [&](const auto& ids, const juce::String& name, bool active, int version) {
        layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ids[0], version}, name + " Active", active));
        for (size_t f = 0; f < fields.size(); ++f)
            layout.add(std::make_unique<juce::AudioParameterFloat>(
                juce::ParameterID{ids[f + 1], version}, name + " " + fields[f],
                juce::NormalisableRange<float>{minimum[f], maximum[f], interval[f]}, 0.0f,
                juce::AudioParameterFloatAttributes{}.withLabel(units[f])));
        layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ids[8], version}, name + " Pitch",
            juce::NormalisableRange<float>{-36, 36, 0.01f}, 0.0f,
            juce::AudioParameterFloatAttributes{}.withLabel("st")));
    };
    addVoiceCard(leadParameterIds, "Lead", true, 1);
    for (size_t slot = 1; slot < 16; ++slot) {
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{toneParameterId(slot, "WaveRaw"), 1}, "FX " + juce::String(int(slot)) + " Wave Raw", false));
        percent(int(waveExtraParameterStart + (slot - 1) * 2 + 1),
            ("FX " + juce::String(int(slot)) + " Wave Shape Amount").toRawUTF8(), 50);
    }
    for (size_t slot = 1; slot < 16; ++slot)
        layout.add(std::make_unique<DiscreteAudioParameterInt>(
            juce::ParameterID{toneParameterId(slot, "WaveQuality"), 1},
            "FX " + juce::String(int(slot)) + " Wave Quality", 0, 2, 0,
            juce::AudioParameterIntAttributes{}.withStringFromValueFunction([](int value, int) {
                return juce::String(Waveshaper::qualityNames[size_t(std::clamp(value, 0, 2))]);
            }).withValueFromStringFunction([](const juce::String& text) {
                if (text.trim().equalsIgnoreCase("2x")) return 1;
                if (text.trim().equalsIgnoreCase("4x")) return 2;
                return std::clamp(text.getIntValue(), 0, 2);
            })));
    for (size_t slot = 1; slot < 16; ++slot)
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID{toneParameterId(slot, "WaveLevelMatch"), 1},
            "FX " + juce::String(int(slot)) + " Wave Level Match", false));
    for (size_t slot = 0; slot < localMixParameterIdStorage.size(); ++slot)
        percent(int(localMixParameterStart + slot), ("Mix " + juce::String(int(slot + 1)) + " Balance").toRawUTF8(), 50);
    for (size_t slot = 1; slot < 16; ++slot)
        layout.add(std::make_unique<DiscreteAudioParameterInt>(
            juce::ParameterID{toneParameterId(slot, "WaveAlgorithm"), 1},
            "FX " + juce::String(int(slot)) + " Wave Algorithm", 0, 19, 0,
            juce::AudioParameterIntAttributes{}.withStringFromValueFunction([](int value, int) {
                return value == 0 ? juce::String("Follow legacy Shape") : juce::String(Waveshaper::shapeNames[size_t(std::clamp(value - 1, 0, 18))]);
            }).withValueFromStringFunction([](const juce::String& text) {
                for (size_t i = 0; i < Waveshaper::shapeNames.size(); ++i)
                    if (text.trim().equalsIgnoreCase(Waveshaper::shapeNames[i])) return int(i + 1);
                return 0;
            })));
    const auto appendDescriptor = [&](const juce::String& id, const juce::String& name, const auto& d, int version = 1) {
        if (id.endsWith("convolution_space")) {
            juce::StringArray choices;
            for (const auto* space : FactoryConvolution::names) choices.add(juce::String(space) + " (synthetic)");
            layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 1}, name, choices, int(d.initial)));
        } else if (d.discrete && d.min == 0 && d.max == 1) {
            layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{id, version}, name, d.initial >= .5f));
        } else if (d.discrete) {
            layout.add(std::make_unique<DiscreteAudioParameterInt>(juce::ParameterID{id, version}, name,
                int(d.min), int(d.max), int(d.initial)));
        } else {
            juce::NormalisableRange<float> range(d.min, d.max);
            if (d.min > 0 && d.max / d.min >= 20) range.setSkewForCentre(std::sqrt(d.min * d.max));
            layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id, version}, name, range, d.initial,
                juce::AudioParameterFloatAttributes{}.withLabel(d.unit)));
        }
    };
    // Append new Reverb fields after every historical Creative slot block.
    for (int pass = 0; pass < 2; ++pass)
        for (size_t slot = 1; slot < 16; ++slot)
            for (size_t p = pass == 0 ? 0 : legacyCreativeParameterCount;
                 p < (pass == 0 ? legacyCreativeParameterCount : releasedCreativeParameterCount); ++p) {
                const auto& d = creativeParameters[p];
                appendDescriptor(creativeParameterId(slot, p), "FX " + juce::String(int(slot)) + " " + d.label, d);
            }
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t p = 0; p < legacyUtilityParameterCount; ++p) {
            const auto& d = utilityParameters[p];
            appendDescriptor(utilityParameterId(slot, p), "FX " + juce::String(int(slot)) + " " + d.label, d);
        }
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t p = releasedCreativeParameterCount; p < preGlitchCreativeParameterCount; ++p) {
            const auto& d = creativeParameters[p];
            appendDescriptor(creativeParameterId(slot, p), "FX " + juce::String(int(slot)) + " " + d.label, d);
        }
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t p = 0; p < spectralMorphParameterCount; ++p) {
            const auto id = spectralMorphParameterId(slot, p);
            const auto name = "FX " + juce::String(int(slot)) + " Spectral " + spectralMorphParameters[p].label;
            if (p == 1 || p == 2) {
                const auto choices = p == 1 ? juce::StringArray{"Magnitude", "Envelope"}
                                           : juce::StringArray{"1024", "2048", "4096"};
                layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 1}, name, choices,
                    int(spectralMorphParameters[p].initial)));
            } else appendDescriptor(id, name, spectralMorphParameters[p]);
        }
    for (size_t slot = 1; slot < 16; ++slot)
        layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{stereoMonoParameterId(slot), 1},
            "FX " + juce::String(int(slot)) + " Mono Audition", false));
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t p = preGlitchCreativeParameterCount; p < preTuneCreativeParameterCount; ++p) {
            const auto& d = creativeParameters[p];
            const auto id = creativeParameterId(slot, p);
            const auto name = "FX " + juce::String(int(slot)) + " " + d.label;
            const auto field = static_cast<CreativeParameter>(p);
            if (field == CreativeParameter::glitchPattern || field == CreativeParameter::glitchGrid) {
                const auto choices = field == CreativeParameter::glitchPattern
                    ? juce::StringArray{"Triplet Reverse", "Straight Ratchet", "Reverse Pickup", "Octave Cut"}
                    : juce::StringArray{"Immediate", "1/16", "1/8 Triplet", "Next Beat"};
                layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 1}, name, choices, int(d.initial)));
            } else appendDescriptor(id, name, d);
        }
    percent(int(sidechainBlendParameterIndex), "Sidechain Blend", 0.0f, 2);
    addVoiceCard(sidechainParameterIds, "Sidechain", false, 3);
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t band = 0; band < SpatialEqSettings::bandCount; ++band)
            for (size_t p = 0; p < spatialEqFieldsPerBand; ++p) {
                const auto& d = processorRouting::spatialEqFields[p];
                const auto id = spatialEqBandParameterId(slot, band, p);
                const auto name = "FX " + juce::String(int(slot)) + " 3D EQ Band " + juce::String(int(band + 1)) + " " + d.label;
                if (p == processorRouting::spatialShape)
                    layout.add(std::make_unique<SpatialEqShapeParameter>(juce::ParameterID{id, 1}, name));
                else appendDescriptor(id, name, d);
            }
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t band = 0; band < SpatialEqSettings::bandCount; ++band) {
            const auto name = "FX " + juce::String(int(slot)) + " 3D EQ Band " + juce::String(int(band + 1)) + " Slope";
            layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{spatialEqSlopeParameterId(slot, band), 1},
                name, processorRouting::spatialEqSlopeNames, int(processorRouting::spatialEqDefaultSlopeIndex)));
        }
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t band = 0; band < SpatialEqSettings::bandCount; ++band)
            for (size_t p = 0; p < spatialEqDynamicFieldsPerBand; ++p) {
                const auto& d = processorRouting::spatialEqDynamicFields[p];
                const auto id = spatialEqDynamicParameterId(slot, band, p);
                const auto prefix = "FX " + juce::String(int(slot)) + " 3D EQ Band " + juce::String(int(band + 1)) + " Dynamics";
                if (p == processorRouting::dynamicMode)
                    layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 1}, prefix,
                        processorRouting::spatialEqDynamicModeNames, int(d.initial)));
                else if (p == processorRouting::dynamicAttack || p == processorRouting::dynamicRelease) {
                    // Match the traced normalized default as well as the endpoints.
                    const auto tracedDefault = p == processorRouting::dynamicAttack ? .403023839f : .394953758f;
                    const auto skew = std::log(tracedDefault) / std::log((d.initial - d.min) / (d.max - d.min));
                    layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id, 1}, prefix + " " + d.label,
                        juce::NormalisableRange<float>(d.min, d.max, 0.f, skew), d.initial,
                        juce::AudioParameterFloatAttributes{}.withLabel(d.unit)));
                } else appendDescriptor(id, prefix + " " + d.label, d);
            }
    for (size_t slot = 0; slot < 16; ++slot)
        layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{fxVolumeMatchParameterId(slot), 1},
            slot == 0 ? juce::String("Chorale Volume Match") : "FX " + juce::String(int(slot)) + " Volume Match", false));
    layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{masterGainMatchParameterId, 1}, "Gain Match", false));
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t p = legacyUtilityParameterCount; p < utilityParameterCount; ++p) {
            const auto& d = utilityParameters[p];
            appendDescriptor(utilityParameterId(slot, p), "FX " + juce::String(int(slot)) + " Auto Level " + d.label, d, 4);
        }
    for (size_t slot = 1; slot < 16; ++slot)
        layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{crossoverSlopeParameterId(slot), 5},
            "FX " + juce::String(int(slot)) + " Multiband Transition", juce::StringArray{"Wide", "Medium", "Narrow"}, 0));
    for (size_t slot = 1; slot < 16; ++slot)
        for (size_t p = preTuneCreativeParameterCount; p < creativeParameterCount; ++p) {
            const auto& d = creativeParameters[p];
            const auto name = "FX " + juce::String(int(slot)) + " Tune " + d.label;
            const auto id = creativeParameterId(slot, p);
            if (p == size_t(CreativeParameter::tuneKey) || p == size_t(CreativeParameter::tuneScale)) {
                const auto names = p == size_t(CreativeParameter::tuneKey)
                    ? juce::StringArray{"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"}
                    : juce::StringArray{"Chromatic","Major","Minor","Harmonic minor","Custom"};
                layout.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 6}, name, names, 0));
            } else appendDescriptor(id, name, d, 6);
        }
    for (size_t slot = 0; slot < 8; ++slot) {
        std::array<const char*, 9> ids;
        for (size_t field = 0; field < ids.size(); ++field)
            ids[field] = voiceRealParameterId(slot, field);
        const auto name = "Voice " + juce::String(int(slot + 1));
        addVoiceCard(ids, name + " Real", true, 7);
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            juce::ParameterID{voiceRealModeParameterId(slot), 7}, name + " Source",
            juce::StringArray{"Fake", "Real"}, 0));
    }
    for (size_t block = 0; block < 2; ++block)
      for (size_t slot = 1; slot < 16; ++slot)
        for (size_t field = block == 0 ? 0 : legacyHarmonicsParameterCount;
             field < (block == 0 ? legacyHarmonicsParameterCount : harmonicsParameterCount); ++field) {
            const auto& d = harmonicsParameters[field];
            const auto id = harmonicsParameterId(slot, field);
            const auto name = "FX " + juce::String(int(slot)) + " Harmonics " + d.id;
            const int version = field < legacyHarmonicsParameterCount ? 8 : 9;
            if (d.discrete) layout.add(std::make_unique<juce::AudioParameterBool>(
                juce::ParameterID{id, version}, name, d.defaultValue >= .5f));
            else {
                juce::NormalisableRange<float> range(d.min, d.max);
                if (d.min > 0 && d.max / d.min >= 20) range.setSkewForCentre(std::sqrt(d.min * d.max));
                layout.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id, version}, name,
                    range, d.defaultValue, juce::AudioParameterFloatAttributes{}.withLabel(d.unit)));
            }
        }
    return layout;
}

Settings Processor::settings() const {
    std::array<float, parameterIds.size()> raw{};
    for (size_t i = 0; i < raw.size(); ++i) raw[i] = values[i]->load(std::memory_order_relaxed);
    return settingsFromValues(raw);
}

Settings Processor::settingsFromValues(const std::array<float, parameterIds.size()>& raw) const {
    const auto value = [&](size_t i) { return raw[i]; };
    Settings result;
    result.pitchEngine = getPitchEngineMode();
    result.level = value(0) * 0.01f;
    result.doubles = value(1) * 0.01f;
    result.human = value(2) * 0.01f;
    result.width = value(3) * 0.01f;
    result.formant = value(4);
    result.levelOn = value(5) >= 0.5f;
    result.doubleOn = value(6) >= 0.5f;
    result.formantOn = value(7) >= 0.5f;
    result.bypass = value(8) >= 0.5f;
    result.outputGainDb = value(9);
    result.advanced = value(10) >= 0.5f;
    for (size_t v = 0; v < result.voiceSettings.size(); ++v) {
        const size_t i = voiceParameterIndex(v, 0);
        result.voiceSettings[v] = {value(i) >= 0.5f, value(i + 1), value(i + 2), value(i + 3),
                                   value(i + 4), value(i + 5), value(i + 6), value(i + 7),
                                   value(78 + v), value(86 + v) >= 0.5f};
        const size_t real = realVoiceParameterIndex(v, 0);
        result.realVoiceSettings[v] = {value(real) >= .5f, value(real + 1), value(real + 2), value(real + 3),
                                       value(real + 4), value(real + 5), value(real + 6), value(real + 7),
                                       value(real + 8), true};
        if (value(real + 9) >= .5f) result.realVoices |= uint8_t(1u << v);
    }
    result.choraleOn = value(43) >= 0.5f;
    result.choraleMix = value(44) * 0.01f;
    result.choraleMotion = value(45) * 0.01f;
    result.fxAutomation = true;
    processorRouting::applyFxSettings(result.fxSettings, [&](size_t slot, size_t field) {
        return value(slot == 0 ? 43 + field : 94 + (slot - 1) * 3 + field);
    });
    for (size_t slot = 1; slot < 16; ++slot) {
        processorRouting::applyToneSettings(result.fxSettings[slot], [&](size_t field) {
            return value(toneParameterIndex(slot, field));
        });
        result.fxSettings[slot].crossoverSlope = int(value(crossoverSlopeParameterStart + slot - 1));
        for (size_t field = 0; field < harmonicsParameterCount; ++field)
            result.fxSettings[slot].harmonics.values[field] = value(harmonicsParameterIndex(slot, field));
        auto& spatialBands = result.fxSettings[slot].spatialEq.bands;
        for (size_t band = 0; band < spatialBands.size(); ++band) {
            processorRouting::SpatialEqValues v{};
            for (size_t p = 0; p < v.size(); ++p) v[p] = value(spatialEqParameterIndex(slot, band, p));
            spatialBands[band] = processorRouting::spatialEqBandFromValues(v);
            spatialBands[band].slopeDbPerOctave = processorRouting::spatialEqSlopeFromIndex(value(spatialEqSlopeParameterIndex(slot, band)));
            processorRouting::SpatialEqDynamicValues dynamics{};
            for (size_t p = 0; p < dynamics.size(); ++p) dynamics[p] = value(spatialEqDynamicParameterIndex(slot, band, p));
            processorRouting::applySpatialEqDynamics(spatialBands[band], dynamics);
        }
        std::array<float, spectralMorphParameterCount> spectralValues{};
        for (size_t p = 0; p < spectralValues.size(); ++p) spectralValues[p] = value(spectralMorphParameterIndex(slot, p));
        result.fxSettings[slot].spectralMorph = spectralMorphFromValues(spectralValues);
        result.fxSettings[slot].monoAudition = value(stereoMonoParameterStart + slot - 1) >= .5f;
        result.fxSettings[slot].waveshaper.raw = value(waveExtraParameterStart + (slot - 1) * 2) >= 0.5f;
        result.fxSettings[slot].waveshaper.shapeAmount = value(waveExtraParameterStart + (slot - 1) * 2 + 1) * 0.01f;
        // Raw overrides quality in Waveshaper; keep the requested quality saved.
        result.fxSettings[slot].waveshaper.quality = std::clamp(int(value(waveQualityParameterStart + slot - 1)), 0, 2);
        result.fxSettings[slot].waveshaper.levelMatch = value(waveLevelMatchParameterStart + slot - 1) >= 0.5f;
        const int algorithm = std::clamp(int(value(waveAlgorithmParameterStart + slot - 1)), 0, 19);
        if (algorithm > 0) result.fxSettings[slot].waveshaper.shape = algorithm - 1;
        for (size_t p = 0; p < creativeParameterCount; ++p)
            result.fxSettings[slot].creative.values[p] = value(creativeParameterIndex(slot, p));
        for (size_t p = 0; p < utilityParameterCount; ++p)
            result.fxSettings[slot].utility.values[p] = value(utilityParameterIndex(slot, p));
    }
    result.tempoBpm = hostTempo.load(std::memory_order_relaxed);
    result.localMixAutomation = true;
    for (size_t slot = 0; slot < result.localMix.size(); ++slot)
        result.localMix[slot] = value(localMixParameterStart + slot) * 0.01f;
    result.globalMix = value(globalMixParameterIndex) * 0.01f;
    result.sidechainBlend = value(sidechainBlendParameterIndex) * 0.01f;
    result.sidechainBlendAutomation = true;
    const auto voiceCard = [&](size_t i) -> VoiceSettings {
        return {value(i) >= 0.5f, value(i + 1), value(i + 2), value(i + 3), value(i + 4),
            value(i + 5), value(i + 6), value(i + 7), value(i + 8), true};
    };
    result.leadSettings = voiceCard(leadParameterStart);
    result.sidechainSettings = voiceCard(sidechainParameterStart);
    result.masterGainMatchRequest = masterMatch.request.load(std::memory_order_acquire);
    result.masterGainMatch = value(masterGainMatchParameterIndex) >= .5f;
    for (size_t slot = 0; slot < fxMatches.size(); ++slot) {
        result.fxVolumeMatchRequests[slot] = fxMatches[slot].request.load(std::memory_order_acquire);
        result.fxVolumeMatch[slot] = value(fxVolumeMatchParameterStart + slot) >= .5f;
    }
    return result;
}

bool Processor::isBusesLayoutSupported(const BusesLayout& layout) const {
    const auto valid = [](juce::AudioChannelSet channels) {
        return channels == juce::AudioChannelSet::mono() || channels == juce::AudioChannelSet::stereo();
    };
    return layout.inputBuses.size() == 2 && layout.outputBuses.size() == 3
            && valid(layout.getMainInputChannelSet()) && valid(layout.getMainOutputChannelSet())
            && (layout.inputBuses[1].isDisabled() || valid(layout.inputBuses[1]))
            && (layout.outputBuses[1].isDisabled() || layout.outputBuses[1] == juce::AudioChannelSet::stereo())
            && (layout.outputBuses[2].isDisabled() || layout.outputBuses[2] == juce::AudioChannelSet::stereo());
}

void Processor::prepareToPlay(double sampleRate, int maxBlock) {
#if JucePlugin_Enable_ARA
    araDry.setSize(getMainBusNumInputChannels(), maxBlock);
    prepareToPlayForARA(sampleRate, maxBlock, getMainBusNumInputChannels(), getProcessingPrecision());
#endif
    align.prepare(sampleRate, maxBlock);
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    processingSampleRate = sampleRate;
    filterMotionInput.prepare(sampleRate);
    resetFilterMotionRuntime();
    sidechainChannels.store(getChannelCountOfBus(true, 1), std::memory_order_relaxed);
    modulationSnapshotSequence.fetch_add(1);
    modulation.prepare(sampleRate);
    discreteHoldUntil.fill(0);
    processedSamples = 0;
    activeTargetMask.fill(false);
    for (auto& target : snapshotTargeted) target.store(false);
    modulationSnapshotSequence.fetch_add(1);
    transportPlaying = glitchHadPpq = glitchHadSamplePosition = false;
    glitchRequests.store(0, std::memory_order_relaxed);
    // Host activation is the only boundary at which integer graph latency may
    // change. A transport stop/reset is not a host deactivation.
    prepared = false;
    juce::String activationError;
    // Commit deferred lifecycle cleanup only now, never against running audio.
    if (!setRoutingGraphLocked(routingDraft, activationError)) routingError = activationError;
    const auto runtimeGraph = processingGraph(routingActive);
    const auto requirements = processingRequirements(runtimeGraph);
    engine.prepare(sampleRate, getMainBusNumInputChannels(), getMainBusNumOutputChannels(), settings(),
                   requirements.rackLatency, requirements.vocalLatency, requirements.independentVoices);
    const auto restored = applyProcessingGraph(runtimeGraph, requirements);
    restartPending = false;
    if (!restored) routingError = juce::String(restored.message);
    grainBridge.publish(engine.grainSnapshot());
        spectralBridge.publish(engine.spectralSnapshots());
    voiceBridge.publish(engine.voiceSnapshots());
    voiceBridge.publishLead(engine.leadSnapshot());
    setLatencySamples(engine.latency());
    metering.publish(engine.meters());
    prepared = true;
}

void Processor::releaseResources() {
#if JucePlugin_Enable_ARA
    releaseResourcesForARA();
#endif
    stopAlignAudition();
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    prepared = false; // Called by the host with processing quiescent.
}

void Processor::reset() {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    if (prepared) {
        modulationSnapshotSequence.fetch_add(1);
        modulation.prepare(processingSampleRate);
        discreteHoldUntil.fill(0);
        processedSamples = 0;
        activeTargetMask.fill(false);
        for (auto& target : snapshotTargeted) target.store(false);
        modulationSnapshotSequence.fetch_add(1);
        engine.reset(settings());
        resetFilterMotionRuntime();
        transportPlaying = glitchHadPpq = glitchHadSamplePosition = false;
        glitchRequests.store(0, std::memory_order_relaxed);
        grainBridge.publish(engine.grainSnapshot());
        spectralBridge.publish(engine.spectralSnapshots());
        voiceBridge.publish(engine.voiceSnapshots());
        voiceBridge.publishLead(engine.leadSnapshot());
        metering.publish(engine.meters());
    }
}

void Processor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) { render(audio, midi, false); }

void Processor::processBlockBypassed(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) { render(audio, midi, true); }

void captureVst3SpatialEqAutomation(Vst3SpatialEqAutomation& automation, juce::AudioProcessorParameter& param,
    void* queue, Vst3SpatialEqAutomation::ReadPoint read, int count, int samples,
    Vst3SpatialEqAutomation::Point last) noexcept {
    const auto index = size_t(param.getParameterIndex());
    if (index < spatialEqParameterStart || index >= spatialEqSlopeParameterStart) return;
    const auto relative = index - spatialEqParameterStart;
    const auto field = relative % spatialEqFieldsPerBand;
    if (field != processorRouting::spatialGain && field != processorRouting::spatialDepth) return;
    const auto& range = processorRouting::spatialEqFields[field];
    automation.add({1 + relative / spatialEqParametersPerSlot,
        (relative % spatialEqParametersPerSlot) / spatialEqFieldsPerBand,
        field == processorRouting::spatialDepth, range.min, range.max},
        queue, read, count, samples, param.getValue(), last);
}

ScopedVst3SpatialEqAutomation::ScopedVst3SpatialEqAutomation(juce::AudioProcessor& instance,
                                                              Vst3SpatialEqAutomation& automation) noexcept {
    if (!automation.empty()) {
        // The patched wrapper is compiled only for VocalStack_VST3.
        processor = &static_cast<Processor&>(instance);
        processor->vst3SpatialAutomation = &automation;
    }
}

ScopedVst3SpatialEqAutomation::~ScopedVst3SpatialEqAutomation() {
    if (processor != nullptr) processor->vst3SpatialAutomation = nullptr;
}

FilterMotionSettings Processor::getFilterMotion(size_t slot) const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    return slot < filterMotionState.size() ? filterMotionState[slot] : FilterMotionSettings{};
}

void Processor::writeFilterMotion(size_t slot, const FilterMotionSettings& settings) {
    const auto packed = packFilterMotion(settings);
    filterMotionState[slot] = unpackFilterMotion(packed);
    filterMotionMailbox[slot].publish(packFilterMotion(filterMotionState[slot]));
}

void Processor::setFilterMotion(size_t slot, const FilterMotionSettings& settings) {
    if (slot == 0 || slot >= filterMotionState.size()) return;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        writeFilterMotion(slot, settings);
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

std::array<float, 8> Processor::getFilterMotionOffsets(size_t slot) const noexcept {
    std::array<float, 8> result{};
    if (slot < filterMotionOffsets.size())
        for (size_t i = 0; i < result.size(); ++i)
            result[i] = filterMotionOffsets[slot][i].load(std::memory_order_relaxed);
    return result;
}

FilterMotionEnvelopeSnapshot Processor::getFilterMotionEnvelope(size_t slot, size_t lane) const noexcept {
    if (slot < filterMotionEnvelopes.size() && lane < filterMotionEnvelopes[slot].size())
        return filterMotionEnvelopes[slot][lane].read();
    return {};
}

void Processor::resetFilterMotionRuntime() noexcept {
    filterMotionInput.reset();
    filterMotionMidiNote.store(-1, std::memory_order_relaxed);
    filterMotionWasDetecting = false;
    smoothedFilterMotion = {};
    for (auto& voice : filterMotionVoices) voice.reset();
    for (auto& slot : filterMotionOffsets)
        for (auto& offset : slot) offset.store(0, std::memory_order_relaxed);
    for (auto& slot : filterMotionEnvelopes)
        for (auto& envelope : slot) envelope.publish({});
}

#if JucePlugin_Enable_ARA
void Processor::setAraMode(bool enabled, bool explicitChoice) {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    if (explicitChoice) araModeExplicit = true;
    if (araMode.load() == enabled) return;
    uint8_t activeModes = 0, enabledVoices = 0;
    for (size_t slot = 0; slot < 8; ++slot) {
        if (isVoiceReal(slot)) activeModes |= uint8_t(1u << slot);
        if (values[realVoiceParameterIndex(slot, 0)]->load() >= .5f) enabledVoices |= uint8_t(1u << slot);
    }
    araMode.store(enabled);
    araDiscoverySignature.clear(); araDiscoveryStatus.clear(); araDiscoverySynced = false;
    alignReference.setHostMode(enabled);
    if (enabled) araPreviousGuideIds = araDocumentIds(true);
    for (size_t slot = 0; slot < 8; ++slot) {
        if (bool(activeModes & (1u << slot)) != bool(otherAraVoiceModes & (1u << slot)))
            setParameterValue(voiceRealModeParameterId(slot), bool(otherAraVoiceModes & (1u << slot)) ? 1.f : 0.f);
        if (bool(enabledVoices & (1u << slot)) != bool(otherAraEnabledVoices & (1u << slot)))
            setParameterValue(voiceRealParameterId(slot, 0), bool(otherAraEnabledVoices & (1u << slot)) ? 1.f : 0.f);
    }
    otherAraVoiceModes = activeModes;
    otherAraEnabledVoices = enabledVoices;
    alignPlaybackRevision = std::numeric_limits<uint64_t>::max();
    alignPlaybackGeneration.fetch_add(1, std::memory_order_release);
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}
void Processor::flushAraPublications() {
    std::lock_guard lock(araPublicationMutex);
    if (!araPublicationGeneration) return;
    if (araPublicationGeneration != alignPlaybackGeneration.load(std::memory_order_acquire)
        || publishAraAudio(araPendingPublications)) {
        araPendingPublications.clear();
        araPublicationGeneration = 0;
    }
}
bool Processor::araReferenceIsCurrent() {
    if (!araMode.load()) return true;
    const auto guides = araDocumentIds(true);
    const auto dubs = araDocumentIds(false);
    const auto state = alignReference.callbacks().snapshot();
    for (const auto& lane : state.lanes) {
        if (!lane.reference) continue;
        return std::none_of(lane.clips.begin(), lane.clips.end(), [&](const auto& clip) {
            if (clip.id.starts_with("ara-guide-")) return !std::binary_search(guides.begin(), guides.end(), clip.id);
            if (clip.id.starts_with("ara-dub-")) return !std::binary_search(dubs.begin(), dubs.end(), clip.id);
            return false;
        });
    }
    return true;
}
#endif
ReferenceViewCallbacks Processor::referenceViewCallbacks() {
    auto callbacks = alignReference.callbacks();
#if JucePlugin_Enable_ARA
    callbacks.araAvailable = [this] { return isEditorView() || isPlaybackRenderer(); };
    callbacks.araMode = [this] { return araMode.load(); };
    callbacks.setAraMode = [this](bool enabled) { setAraMode(enabled, true); };
    callbacks.importAraSelection = [this](bool guide) { return importAraSelection(guide); };
    callbacks.araDiscoveryStatus = [this] { const std::lock_guard<std::recursive_mutex> lock(controlMutex); return araDiscoveryStatus; };
    const auto snapshot = callbacks.snapshot;
    callbacks.snapshot = [this, snapshot] {
        auto state = snapshot();
        if (!araMode.load()) return state;
        const auto available = araDocumentIds(false);
        const auto guides = araDocumentIds(true);
        const auto local = araPlaybackIds();
        const auto published = araPublishedIds();
        const auto owned = araOwnedDocumentIds();
        for (const auto& id : published) state.revision ^= std::hash<std::string>{}(id) * 1099511628211ull;
        for (const auto& id : available) state.revision ^= std::hash<std::string>{}(id);
        for (const auto& id : guides) state.revision ^= std::hash<std::string>{}(id) * 16777619u;
        for (auto& lane : state.lanes) {
            if (std::any_of(lane.clips.begin(), lane.clips.end(), [&](const auto& clip) {
                    if (clip.id.starts_with("ara-dub-")) return !std::binary_search(available.begin(), available.end(), clip.id);
                    if (clip.id.starts_with("ara-guide-")) return !std::binary_search(guides.begin(), guides.end(), clip.id);
                    return false;
                })) lane.alignmentMessage = "Host item unavailable; waiting for the host to synchronize.";
            else if (!lane.aligning) {
                bool remote = false, pending = false;
                for (const auto& clip : lane.clips)
                    if (clip.id.starts_with("ara-dub-") && std::binary_search(owned.begin(), owned.end(), clip.id)
                        && !std::binary_search(local.begin(), local.end(), clip.id)) {
                        remote = true;
                        pending |= !std::binary_search(published.begin(), published.end(), clip.id);
                    }
                if (remote && lane.alignmentMessage.isEmpty()) lane.alignmentMessage = pending ? "Preparing host playback…" : "Published to the assigned ARA instance.";
            }
        }
        return state;
    };
    const auto alignClip = callbacks.alignClip;
    callbacks.alignClip = [this, alignClip](const std::string& lane, const std::string& clip, auto done) {
        if (!araReferenceIsCurrent()) { if (done) done("Host reference unavailable. Wait for synchronization or select another REF lane."); return; }
        if (!claimAraLane(lane, clip)) { if (done) done("Host document is changing. Try again shortly."); return; }
        alignClip(lane, clip, std::move(done));
    };
    const auto fade = callbacks.fade;
    callbacks.fade = [this, fade](const std::string& lane, const std::string& clip, bool out, double amount, double curve) {
        if (!fade(lane, clip, out, amount, curve)) return false;
        claimAraLane(lane, clip); return true;
    };
    const auto mute = callbacks.mute;
    callbacks.mute = [this, mute](const std::string& lane, const std::string& clip) {
        if (!mute(lane, clip)) return false;
        claimAraLane(lane, clip); return true;
    };
    const auto useAligned = callbacks.useAligned;
    callbacks.useAligned = [this, useAligned](const std::string& lane, const std::string& clip, bool enabled) {
        if (!useAligned(lane, clip, enabled)) return false;
        claimAraLane(lane, clip); return true;
    };
    const auto useLaneAligned = callbacks.useLaneAligned;
    callbacks.useLaneAligned = [this, useLaneAligned](const std::string& lane, bool enabled) {
        if (!useLaneAligned(lane, enabled)) return false;
        claimAraLane(lane); return true;
    };
    const auto split = callbacks.split;
    callbacks.split = [this, split](const std::string& lane, double beat) {
        if (!split(lane, beat)) return false;
        claimAraLane(lane); return true;
    };
    const auto erase = callbacks.erase;
    callbacks.erase = [this, erase](const std::string& lane, double first, double last) {
        if (!erase(lane, first, last)) return false;
        claimAraLane(lane); return true;
    };
    const auto resize = callbacks.resize;
    callbacks.resize = [this, resize](const std::string& lane, const std::string& clip, double first, double last, bool stretch) {
        if (!resize(lane, clip, first, last, stretch)) return false;
        claimAraLane(lane, clip); return true;
    };
    const auto draw = callbacks.draw;
    callbacks.draw = [this, draw](const std::string& lane, double first, double last, const std::string& seedLane, const std::string& seed) {
        if (!draw(lane, first, last, seedLane, seed)) return false;
        claimAraLane(lane); return true;
    };
    const auto splitMany = callbacks.splitMany;
    callbacks.splitMany = [this, splitMany](const std::string& lane, const std::vector<double>& positions) {
        if (!splitMany(lane, positions)) return false;
        claimAraLane(lane); return true;
    };
    const auto joinClips = callbacks.joinClips;
    callbacks.joinClips = [this, joinClips](const std::string& lane, const std::vector<std::string>& ids) {
        if (!joinClips(lane, ids)) return false;
        claimAraLane(lane); return true;
    };
    const auto alignLane = callbacks.alignLane;
    callbacks.alignLane = [this, alignLane](const std::string& lane, auto done) {
        if (!araReferenceIsCurrent()) { if (done) done("Host reference unavailable. Wait for synchronization or select another REF lane."); return; }
        if (!claimAraLane(lane)) { if (done) done("Host document is changing. Try again shortly."); return; }
        alignLane(lane, std::move(done));
    };
    const auto tuneClip = callbacks.tuneClip;
    callbacks.tuneClip = [this, tuneClip](const std::string& lane, const std::string& clip, auto done) {
        if (!claimAraLane(lane, clip)) { if (done) done("Host document is changing. Try again shortly."); return; }
        tuneClip(lane, clip, std::move(done));
    };
    const auto tuneLane = callbacks.tuneLane;
    callbacks.tuneLane = [this, tuneLane](const std::string& lane, auto done) {
        if (!claimAraLane(lane)) { if (done) done("Host document is changing. Try again shortly."); return; }
        tuneLane(lane, std::move(done));
    };
#endif
    callbacks.monitorEnabled = [this] { return alignMonitorEnabled.load(std::memory_order_relaxed); };
    callbacks.setMonitor = [this](bool on) {
        alignMonitorEnabled.store(on, std::memory_order_relaxed);
        if (!on) stopAlignAudition();
    };
    callbacks.audition = [this](size_t slot, double first, double last) {
        startAlignAudition(slot, first, last);
    };
    callbacks.stopAudition = [this] { stopAlignAudition(); };
    callbacks.auditionActive = [this] {
        return alignAuditionToken.load(std::memory_order_acquire) != 0;
    };
    return callbacks;
}

void Processor::startAlignAudition(size_t slot, double firstBeat, double lastBeat) {
    if (!alignMonitorEnabled.load(std::memory_order_relaxed) || slot >= 8
        || !std::isfinite(firstBeat) || !std::isfinite(lastBeat)
        || firstBeat < 0.0 || lastBeat <= firstBeat) return;
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    alignAuditionToken.store(0, std::memory_order_release);
    alignAuditionSlot.store(slot, std::memory_order_relaxed);
    alignAuditionFirst.store(firstBeat, std::memory_order_relaxed);
    alignAuditionLast.store(lastBeat, std::memory_order_relaxed);
    alignAuditionToken.store(++alignAuditionSerial, std::memory_order_release);
}

void Processor::stopAlignAudition() noexcept {
    alignAuditionToken.store(0, std::memory_order_release);
}

void Processor::renderAlignAudition(juce::AudioBuffer<float>& audio, const AlignPlayback* playback) noexcept {
    auto token = alignAuditionToken.load(std::memory_order_acquire);
    if (token == 0) return;
    const auto slot = alignAuditionSlot.load(std::memory_order_relaxed);
    const auto first = alignAuditionFirst.load(std::memory_order_relaxed);
    const auto last = alignAuditionLast.load(std::memory_order_relaxed);
    if (token != alignAuditionToken.load(std::memory_order_acquire)) return;
    if (audioAuditionToken != token) {
        audioAuditionToken = token;
        audioAuditionFrames = audioAuditionWaitFrames = 0;
    }
    const auto finish = [&] {
        alignAuditionToken.compare_exchange_strong(token, 0, std::memory_order_acq_rel);
    };
    // Audition monitors a single baked version on Main Out, independently of
    // the voice's routing and controls. Clear every output for this block.
    for (int channel = 0; channel < std::min(audio.getNumChannels(), getTotalNumOutputChannels()); ++channel)
        audio.clear(channel, 0, audio.getNumSamples());
    if (!playback) {
        audioAuditionWaitFrames += uint64_t(audio.getNumSamples());
        if (audioAuditionWaitFrames >= uint64_t(2.0 * processingSampleRate)) finish();
        return;
    }
    if (playback->auditionPlayback) playback = playback->auditionPlayback.get();
    if (!playback->lanes[slot].assigned) {
        finish();
        return;
    }
    audioAuditionWaitFrames = 0;
    auto main = getBusBuffer(audio, false, 0);
    auto* left = main.getWritePointer(0);
    auto* right = main.getNumChannels() == 2 ? main.getWritePointer(1) : nullptr;

    const auto& tempo = playback->tempo;
    const auto& points = tempo.observations();
    const auto secondsAt = [&](double beat) {
        return points.empty() ? beat * 60.0 / playback->bpm : tempo.secondsAt(beat);
    };
    const auto beatAt = [&](double seconds) {
        if (points.empty()) return seconds * playback->bpm / 60.0;
        const auto next = std::upper_bound(points.begin(), points.end(), seconds,
            [](double target, const auto& point) { return target < point.seconds; });
        if (next == points.begin())
            return next->beat + (seconds - next->seconds) * next->bpm / 60.0;
        const auto& prior = *std::prev(next);
        if (next == points.end())
            return prior.beat + (seconds - prior.seconds) * prior.bpm / 60.0;
        return prior.beat + (next->beat - prior.beat) * (seconds - prior.seconds) / (next->seconds - prior.seconds);
    };
    const auto start = secondsAt(first);
    const auto end = secondsAt(last);
    for (int i = 0; i < main.getNumSamples(); ++i, ++audioAuditionFrames) {
        const double seconds = start + double(audioAuditionFrames) / processingSampleRate;
        if (seconds >= end) { finish(); break; }
        const auto sample = playback->sample(slot, beatAt(seconds));
        if (right) { left[i] = sample[0]; right[i] = sample[1]; }
        else left[i] = .5f * (sample[0] + sample[1]);
    }
    if (start + double(audioAuditionFrames) / processingSampleRate >= end) finish();
}

void Processor::render(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi, bool hostBypass) {
    juce::ScopedNoDenormals noDenormals;
    if (!prepared)
        return;
    if (meterResetRequested.exchange(false, std::memory_order_relaxed))
        engine.resetMeters();
    const int samples = audio.getNumSamples();
    double ppq = std::numeric_limits<double>::quiet_NaN();
    double bpm = ppq;
    bool playing = false, hasSamplePosition = false;
    int64_t samplePosition = 0;
    if (auto* playHead = getPlayHead()) {
        if (auto position = playHead->getPosition()) {
            if (auto reportedBpm = position->getBpm()) {
                bpm = *reportedBpm;
                modulation.setTempo(bpm);
                if (std::isfinite(bpm) && bpm > 0) hostTempo.store(bpm, std::memory_order_relaxed);
            }
            if (auto beat = position->getPpqPosition()) {
                ppq = *beat;
                if (std::isfinite(ppq)) alignReference.observePlayhead(ppq);
            }
            if (const auto signature = position->getTimeSignature(); signature && signature->numerator > 0 && signature->denominator > 0) {
                const double barLength = 4.0 * signature->numerator / signature->denominator;
                const auto barStart = position->getPpqPositionOfLastBarStart().orFallback(0.0);
                const auto barNumber = position->getBarCount().orFallback(int64_t(std::llround(barStart / barLength)));
                alignReference.observeMeter(signature->numerator, signature->denominator, barStart, barNumber);
            }
            if (auto sample = position->getTimeInSamples()) { samplePosition = *sample; hasSamplePosition = true; }
            playing = position->getIsPlaying();
        }
    }
    const bool bypassed = hostBypass || values[8]->load(std::memory_order_relaxed) >= .5f;
    if (playing || bypassed) stopAlignAudition();
    if (samples == 0) return;
    const bool hasPpq = playing && std::isfinite(ppq) && std::isfinite(bpm) && bpm > 0;
    const double beatPerSample = hasPpq ? bpm / (60.0 * processingSampleRate) : 0;
    const bool sampleClock = hasSamplePosition && glitchHadSamplePosition;
    const double ppqTolerance = std::max(.02, 4 * beatPerSample);
    const bool positionJump = sampleClock && std::abs(double(samplePosition) - double(glitchExpectedSamplePosition)) > 1.0;
    const bool beatJump = hasPpq && glitchHadPpq && (ppq < glitchExpectedPpq - ppqTolerance
        || (!sampleClock && ppq > glitchExpectedPpq + ppqTolerance));
    const bool discontinuity = transportPlaying && (!playing || positionJump || beatJump);
    if (playing && !transportPlaying) modulation.retrigger(ModulationRetrigger::transport);
    transportPlaying = playing;
    glitchHadPpq = hasPpq;
    glitchHadSamplePosition = playing && hasSamplePosition;
    glitchExpectedPpq = ppq + samples * beatPerSample;
    glitchExpectedSamplePosition = hasSamplePosition ? samplePosition + samples : 0;
    const auto uiTriggers = glitchRequests.exchange(0, std::memory_order_relaxed);
    if (hasSamplePosition)
        alignReference.observeTransport(ppq, bpm, samplePosition, processingSampleRate, playing);
    auto mainInput = getBusBuffer(audio, true, 0);
    auto mainOutput = getBusBuffer(audio, false, 0);
    const int auxiliaryChannels = getChannelCountOfBus(true, 1);
    auto auxiliary = getBusBuffer(audio, true, 1);
    sidechainChannels.store(auxiliaryChannels, std::memory_order_relaxed);
    // Align: capture dub (main input) + guide (sidechain); play the aligned dub in front of the graph.
    const auto* playback = alignPlaybackExchange.acquire();
    const auto playbackGeneration = alignPlaybackGeneration.load(std::memory_order_acquire);
    const bool playbackCurrent = playback && playback->generation == playbackGeneration
        && std::abs(playback->rate - processingSampleRate) < 1e-6;
    bool playbackReady = playbackCurrent && hasPpq;
    bool useHostRegions = false, araDryReady = false;
#if JucePlugin_Enable_ARA
    useHostRegions = araMode.load() && isPlaybackRenderer();
    if (isPlaybackRenderer()) {
        const bool allowAra = useHostRegions && !hostBypass && samples <= araDry.getNumSamples();
        prepareAraReplacement(allowAra && playbackReady, allowAra);
        if (auto* playhead = getPlayHead()) processBlockForARA(mainInput, isRealtime(), playhead);
        araDryReady = araDryAvailable();
        if (useHostRegions) playbackReady = playbackReady && araReplacementApplied();
    }
#endif
    const float* alignDub[2] = {mainInput.getReadPointer(0), mainInput.getReadPointer(std::min(1, mainInput.getNumChannels() - 1))};
    const float* alignGuide[2] = {auxiliaryChannels > 0 ? auxiliary.getReadPointer(0) : nullptr,
        auxiliaryChannels > 0 ? auxiliary.getReadPointer(std::min(1, auxiliaryChannels - 1)) : nullptr};
    const float* alignedL = nullptr;
    const float* alignedR = nullptr;
    const bool alignActive = !useHostRegions && !hostBypass && align.process(alignDub, std::min(2, mainInput.getNumChannels()),
        alignGuide, std::min(2, auxiliaryChannels), samples, playing && hasSamplePosition, samplePosition, alignedL, alignedR, ppq, bpm);
    const bool modulationIdle = modulation.isIdle();
    const auto blockBaseSettings = settings();
    std::array<NodeType, 16> motionTypes{};
    std::array<bool, 16> motionSlots{};
    bool motionActive = false, detectPitch = false, restrictedPitch = false;
    for (size_t slot = 1; slot < motionSlots.size(); ++slot) {
        filterMotionMailbox[slot].read(audioFilterMotion[slot], filterMotionRevisions[slot]);
        const auto type = motionTypes[slot] = filterMotionTypes[slot].load(std::memory_order_relaxed);
        if (type == NodeType::harmonics) {
            motionSlots[slot] = blockBaseSettings.fxSettings[slot].harmonics[HarmonicsParameter::pitchTracking] >= .5f;
            motionActive |= motionSlots[slot];
            detectPitch |= motionSlots[slot];
            const auto& h = blockBaseSettings.fxSettings[slot].harmonics;
            restrictedPitch |= motionSlots[slot] && (h[HarmonicsParameter::pitchLow] > 50 || h[HarmonicsParameter::pitchHigh] < 1200);
            continue;
        }
        const bool eq = type == NodeType::equalizer || type == NodeType::spatialEq;
        if (!eq && type != NodeType::xpFilter && type != NodeType::synthFilter) {
            for (auto& shown : filterMotionOffsets[slot]) shown.store(0, std::memory_order_relaxed);
            smoothedFilterMotion[slot] = {};
            filterMotionVoices[slot].reset();
            continue;
        }
        const auto& m = audioFilterMotion[slot];
        const auto envelope = eq && m.envelopePerBand
            ? std::any_of(m.bandEnvelopes.begin(), m.bandEnvelopes.end(), [](const auto& e) { return e.enabled; })
            : m.envelope.enabled;
        const auto moving = std::any_of(smoothedFilterMotion[slot].begin(), smoothedFilterMotion[slot].end(),
            [](float shift) { return shift != 0; });
        motionSlots[slot] = m.keytrack || envelope || m.offset != 0 || moving;
        motionActive |= motionSlots[slot];
        detectPitch |= m.audioPitch && (m.keytrack || envelope);
        if (!motionSlots[slot]) filterMotionVoices[slot].reset();
    }
    if (filterMotionWasDetecting && !detectPitch) filterMotionInput.resetPitch();
    filterMotionWasDetecting = detectPitch;
    auto event = midi.begin();
    for (int offset = 0; offset < samples;) {
        uint32_t triggers = offset == 0 ? uiTriggers : 0;
        while (event != midi.end() && (*event).samplePosition <= offset) {
            const auto metadata = *event;
            if (metadata.numBytes >= 3) filterMotionInput.midi(metadata.data[0], metadata.data[1], metadata.data[2]);
            if (metadata.numBytes >= 3 && (metadata.data[0] & 0xf0) == 0x90 && metadata.data[2] != 0) {
                if (!modulationIdle) modulation.retrigger(ModulationRetrigger::note);
                const int note = int(metadata.data[1]) - 36;
                if (note >= 0 && note < 30) triggers |= 1u << note;
            }
            ++event;
        }
        if (!modulationIdle && modulation.samplesUntilTick() <= 0) updateModulationValues();
        int count = modulationIdle ? samples - offset : std::min(modulation.samplesUntilTick(), samples - offset);
        if (event != midi.end()) count = std::min(count, std::max(1, (*event).samplePosition - offset));
        if (motionActive) count = std::min(count, 32);
        const float* input[2] = {alignActive ? alignedL + offset : mainInput.getReadPointer(0, offset),
            alignActive ? alignedR + offset : mainInput.getReadPointer(std::min(1, mainInput.getNumChannels() - 1), offset)};
        const float* dryInput[2]{};
#if JucePlugin_Enable_ARA
        if (araDryReady) {
            dryInput[0] = araDry.getReadPointer(0, offset);
            dryInput[1] = araDry.getReadPointer(std::min(1, araDry.getNumChannels() - 1), offset);
        }
#endif
        const float* donor[2] = {auxiliaryChannels > 0 ? auxiliary.getReadPointer(0, offset) : nullptr,
            auxiliaryChannels > 0 ? auxiliary.getReadPointer(std::min(1, auxiliaryChannels - 1), offset) : nullptr};
        float* output[2] = {mainOutput.getWritePointer(0, offset), mainOutput.getWritePointer(std::min(1, mainOutput.getNumChannels() - 1), offset)};
        float* extra[4]{};
        for (int bus = 1; bus <= 2; ++bus) {
            if (getChannelCountOfBus(false, bus) != 2) continue;
            const int channel = getChannelIndexInProcessBlockBuffer(false, bus, 0);
            if (channel < 0 || channel + 1 >= audio.getNumChannels()) continue;
            extra[(bus - 1) * 2] = audio.getWritePointer(channel, offset);
            extra[(bus - 1) * 2 + 1] = audio.getWritePointer(channel + 1, offset);
        }
        engine.setAuxiliaryOutputs(extra[0], extra[1], extra[2], extra[3]);
        engine.setGlitchSpan(ppq + offset * beatPerSample, bpm, playing, offset == 0 && discontinuity, triggers);
        const bool hearArrangement = useHostRegions || alignMonitorEnabled.load(std::memory_order_relaxed);
        engine.setAlignPlayback(playbackReady && hearArrangement ? playback : nullptr,
                                ppq + offset * beatPerSample, beatPerSample, offset == 0 && discontinuity);
        const auto renderSpan = [&](const Settings& base) {
            if (!motionActive) {
                engine.process(input, output, count, base, hostBypass, donor, auxiliaryChannels, vst3SpatialAutomation, offset, araDryReady ? dryInput : nullptr);
                return;
            }
            auto effective = base;
            const float smooth = float(-std::expm1(-count / (processingSampleRate * .003)));
            for (size_t slot = 1; slot < motionSlots.size(); ++slot) {
                if (!motionSlots[slot]) continue;
                auto& fx = effective.fxSettings[slot];
                if (motionTypes[slot] == NodeType::harmonics) {
                    const auto low = fx.harmonics[HarmonicsParameter::pitchLow];
                    const auto high = fx.harmonics[HarmonicsParameter::pitchHigh];
                    if (const auto hz = filterMotionInput.detectedPitchHz(low, high)) {
                        fx.harmonics.trackedPitchHz = *hz;
                        fx.harmonics.values[size_t(HarmonicsParameter::band1Frequency)] = *hz;
                    }
                    continue;
                }
                const bool xp = motionTypes[slot] == NodeType::xpFilter;
                const bool standalone = xp || motionTypes[slot] == NodeType::synthFilter;
                const auto cutoff = standalone ? fx.utility[xp ? UtilityParameter::xpCutoff : UtilityParameter::synthCutoff] : 0.f;
                const size_t bands = standalone ? 1 : motionTypes[slot] == NodeType::spatialEq ? fx.spatialEq.bands.size() : fx.eq.bands.size();
                const auto shifts = filterMotionVoices[slot].offsets(audioFilterMotion[slot], filterMotionInput,
                    processingSampleRate, count, standalone, bands, cutoff);
                for (size_t band = 0; band < shifts.size(); ++band) {
                    const float target = std::clamp(shifts[band], -216.f, 216.f);
                    auto& shift = smoothedFilterMotion[slot][band];
                    shift += (target - shift) * smooth;
                    if (std::abs(target - shift) < .001f) shift = target;
                    if (shift != 0) fx.frequencyRatios[band] = std::exp2(shift / 12.f);
                    filterMotionOffsets[slot][band].store(shift, std::memory_order_relaxed);
                }
            }
            // A local ARA replacement leaves its input silent to avoid duplicating the recorded voice.
            // Pitch analysis still needs the original vocal in that case.
            if (detectPitch) {
                const auto* analysis = (useHostRegions && playbackReady && araDryReady) ? dryInput : input;
                for (int i = 0; i < count; ++i)
                    filterMotionInput.feed(.5f * (analysis[0][i] + analysis[1][i]), restrictedPitch);
            }
            engine.process(input, output, count, effective, hostBypass, donor, auxiliaryChannels, vst3SpatialAutomation, offset, araDryReady ? dryInput : nullptr);
        };
        if (modulationIdle || modulation.targets().empty()) renderSpan(blockBaseSettings);
        else renderSpan(settingsFromValues(effectiveValues));
        if (!modulationIdle) modulation.advance(count);
        processedSamples += uint64_t(count);
        offset += count;
    }
    if (!playing && !bypassed && alignMonitorEnabled.load(std::memory_order_relaxed))
        renderAlignAudition(audio, playbackCurrent ? playback : nullptr);
    alignPlaybackExchange.release();
    filterMotionMidiNote.store(filterMotionInput.mostRecentNote(), std::memory_order_relaxed);
    for (size_t slot = 1; slot < filterMotionEnvelopes.size(); ++slot) {
        const auto type = motionTypes[slot];
        const bool eq = type == NodeType::equalizer || type == NodeType::spatialEq;
        const bool perBand = eq && audioFilterMotion[slot].envelopePerBand;
        for (size_t lane = 0; lane < filterMotionEnvelopes[slot].size(); ++lane) {
            const bool active = motionSlots[slot] && (lane != 0) == perBand;
            filterMotionEnvelopes[slot][lane].publish(active ? filterMotionVoices[slot].envelopeSnapshot(lane)
                                                            : FilterMotionEnvelopeSnapshot{});
        }
    }
    grainBridge.publish(engine.grainSnapshot());
        spectralBridge.publish(engine.spectralSnapshots());
    voiceBridge.publish(engine.voiceSnapshots());
    voiceBridge.publishLead(engine.leadSnapshot());
    const auto matchSnapshots = engine.fxVolumeMatchSnapshots();
    for (size_t slot = 0; slot < fxMatches.size(); ++slot)
        fxMatches[slot].published.store(matchSnapshots[slot], std::memory_order_release);
    masterMatch.published.store(engine.masterGainMatchSnapshot(), std::memory_order_release);
    metering.publish(engine.meters());
}

bool Processor::readGrainSnapshot(size_t slot, RoutingGrainFrame& out) const noexcept {
    const auto revision = engine.requestedGrainRevision();
    const auto epoch = engine.grainEpoch();
    const bool valid = grainBridge.read(slot, out, revision, epoch)
        && revision == engine.requestedGrainRevision() && epoch == engine.grainEpoch();
    if (!valid) out = {};
    return valid;
}

void Processor::retainFxMonitor(size_t slot) { fxMonitor.retain(slot); }
void Processor::releaseFxMonitor(size_t slot) { fxMonitor.release(slot); }
bool Processor::readFxMonitor(size_t slot, FxMonitorFrame& out) const {
    return fxMonitor.read(slot, out);
}

void Processor::MatchBridge::send(float seed) noexcept {
    auto previous = request.load(std::memory_order_relaxed);
    while (!request.compare_exchange_weak(previous, volume_match::command(previous, seed),
           std::memory_order_release, std::memory_order_relaxed)) {}
}

VolumeMatchSnapshot Processor::MatchBridge::read(bool enabled) const noexcept {
    const auto requested = request.load(std::memory_order_acquire);
    const auto state = published.load(std::memory_order_acquire);
    auto snapshot = volume_match::unpack(state);
    if ((requested >> 32) != (state >> 35)) {
        const float seed = volume_match::payload(requested);
        if (!std::isnan(seed)) {
            snapshot.hasTrim = std::isfinite(seed);
            snapshot.trimDb = snapshot.hasTrim ? seed : 0.f;
        }
        snapshot.status = std::isfinite(seed) ? VolumeMatchStatus::matched : VolumeMatchStatus::learning;
    }
    if (!enabled) snapshot.status = VolumeMatchStatus::off;
    else if (snapshot.status == VolumeMatchStatus::off)
        snapshot.status = snapshot.hasTrim ? VolumeMatchStatus::matched : VolumeMatchStatus::learning;
    return snapshot;
}

VolumeMatchSnapshot Processor::getFxVolumeMatchSnapshot(size_t slot) const noexcept {
    return slot < fxMatches.size() ? fxMatches[slot].read(values[fxVolumeMatchParameterStart + slot]->load() >= .5f)
                                   : VolumeMatchSnapshot{};
}

VolumeMatchSnapshot Processor::getMasterGainMatchSnapshot() const noexcept {
    return masterMatch.read(values[masterGainMatchParameterIndex]->load() >= .5f);
}

void Processor::requestFxVolumeMatchRelearn(size_t slot) noexcept {
    if (slot < fxMatches.size()) fxMatches[slot].send(volume_match::relearn);
}

void Processor::requestMasterGainMatchRelearn() noexcept { masterMatch.send(volume_match::relearn); }

Meters Processor::getMeters() const {
    return metering.snapshot();
}

juce::AudioProcessorParameter* Processor::getBypassParameter() const {
    return parameters.getParameter("bypass");
}

bool Processor::remoteControlsPageFill(uint32_t index, juce::String& section, uint32_t& id,
                                       juce::String& name,
                                       std::array<juce::AudioProcessorParameter*, CLAP_REMOTE_CONTROLS_COUNT>& slots) noexcept {
    slots.fill(nullptr);
    if (index == 0) {
        section = "Main";
        name = getName();
        id = 1;
        // Keep the original eight controller assignments unchanged.
        for (size_t i = 0; i < slots.size(); ++i)
            slots[i] = parameters.getParameter(parameterIds[i]);
    } else if (index == 1) {
        section = "Output";
        name = "Output";
        id = 2;
        slots[0] = parameters.getParameter("outputGain");
        slots[1] = parameters.getParameter("bypass");
    } else {
        return false;
    }
    return true;
}

namespace {
// Legacy projects contain base64-encoded compressed floats in their XML.
bool decodeAlignSamples(const juce::String& text, std::vector<float>& out) {
    juce::MemoryOutputStream bytes;
    if (!juce::Base64::convertFromBase64(bytes, text)) return false;
    juce::MemoryInputStream in(bytes.getData(), bytes.getDataSize(), false);
    juce::GZIPDecompressorInputStream gz(&in, false);
    juce::MemoryBlock block;
    gz.readIntoMemoryBlock(block);
    out.resize(block.getSize() / sizeof(float));
    std::memcpy(out.data(), block.getData(), out.size() * sizeof(float));
    return !out.empty();
}
} // namespace

juce::ValueTree Processor::copyState() {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    auto state = parameters.copyState();
    state.setProperty("skin", getSkin(), nullptr);
    state.setProperty("pitchEngine", int(getPitchEngineMode()), nullptr);
    state.setProperty("alignMix", align.getMix(), nullptr);
#if JucePlugin_Enable_ARA
    state.setProperty("araMode", araMode.load(), nullptr);
    state.setProperty("otherAraVoiceModes", int(otherAraVoiceModes), nullptr);
    state.setProperty("otherAraEnabledVoices", int(otherAraEnabledVoices), nullptr);
    state.setProperty("araOwnerId", araOwnerId, nullptr);
    state.setProperty("araModeExplicit", araModeExplicit, nullptr);
#endif
    state.setProperty("alignAligned", align.getUseAligned(), nullptr);
    state.setProperty("alignSettings", juce::String(heaven::align::settingsToSpec(align.settings())), nullptr);
    state.setProperty("motionPercent", getMotionPercent(), nullptr);
    state.setProperty(themeProperty, isFlash(), nullptr);
    state.setProperty("advancedVisible", isAdvancedVisible(), nullptr);
    state.setProperty("advancedInitialized", advancedInitialized.load(std::memory_order_relaxed), nullptr);
    state.setProperty("fxSlotLineage", fxSlotLineage, nullptr);
    state.setProperty(autoLevelNodeTypeProperty, int(NodeType::autoLevel), nullptr);
    const auto saveTrim = [&](juce::Identifier key, VolumeMatchSnapshot snapshot) {
        if (snapshot.hasTrim) state.setProperty(key, snapshot.trimDb, nullptr);
        else state.removeProperty(key, nullptr);
    };
    saveTrim("masterGainMatchTrimDb", getMasterGainMatchSnapshot());
    for (size_t slot = 0; slot < fxMatches.size(); ++slot)
        saveTrim(juce::String(fxVolumeMatchParameterId(slot)) + "TrimDb", getFxVolumeMatchSnapshot(slot));
    for (size_t slot = 1; slot < fxSlotOwners.size(); ++slot) {
        const juce::Identifier key("fxSlotOwner" + juce::String(int(slot)));
        const auto& owner = fxSlotOwners[slot];
        if (owner.identity.isNotEmpty())
            state.setProperty(key, juce::String(int(owner.type)) + ":" + owner.identity, nullptr);
        else state.removeProperty(key, nullptr);
    }
    state.removeChild(state.getChildWithName("RoutingGraph"), nullptr);
    state.removeChild(state.getChildWithName("ActiveRoutingGraph"), nullptr);
    state.removeChild(state.getChildWithName("RoutingLayout"), nullptr);
    state.addChild(encodeProcessorGraph(qualitySnapshot(routingDraft), "RoutingGraph"), -1, nullptr);
    state.addChild(encodeProcessorGraph(qualitySnapshot(routingActive), "ActiveRoutingGraph"), -1, nullptr);
    state.addChild(routingLayout.createCopy(), -1, nullptr);
    state.removeChild(state.getChildWithName("Modulation"), nullptr);
    juce::ValueTree mods("Modulation");
    for (const auto& m : modulationState.modulators) {
        juce::ValueTree node("Modulator");
        node.setProperty("id", juce::int64(m.id), nullptr);
        node.setProperty("type", int(m.type), nullptr);
        node.setProperty("rateHz", m.rateHz, nullptr);
        node.setProperty("sync", m.sync, nullptr);
        node.setProperty("division", m.division, nullptr);
        node.setProperty("phase", m.phase, nullptr);
        node.setProperty("depth", m.depth, nullptr);
        node.setProperty("bipolar", m.bipolar, nullptr);
        node.setProperty("retrigger", int(m.retrigger), nullptr);
        node.setProperty("waveform", int(m.waveform), nullptr);
        node.setProperty("shape", m.shape, nullptr);
        node.setProperty("smoothing", m.smoothing, nullptr);
        mods.addChild(node, -1, nullptr);
    }
    for (const auto& a : modulationState.assignments) {
        juce::ValueTree node("Assignment");
        node.setProperty("modulatorId", juce::int64(a.modulatorId), nullptr);
        node.setProperty("targetParameterId", a.targetParameterId, nullptr);
        node.setProperty("depth", a.depth, nullptr);
        node.setProperty("enabled", a.enabled, nullptr);
        mods.addChild(node, -1, nullptr);
    }
    state.addChild(mods, -1, nullptr);
    juce::ValueTree motion("FilterMotion");
    motion.setProperty("version", 1, nullptr);
    const auto defaults = packFilterMotion({});
    for (size_t slot = 1; slot < filterMotionState.size(); ++slot) {
        const auto packed = packFilterMotion(filterMotionState[slot]);
        if (packed == defaults) continue;
        juce::StringArray fields;
        for (float field : packed) fields.add(juce::String(field, 9));
        juce::ValueTree saved("Slot");
        saved.setProperty("index", int(slot), nullptr);
        saved.setProperty("values", fields.joinIntoString(","), nullptr);
        motion.addChild(saved, -1, nullptr);
    }
    if (motion.getNumChildren() != 0) state.addChild(motion, -1, nullptr);
    return state;
}

void Processor::getStateInformation(juce::MemoryBlock& data) {
    data.reset();
    alignReference.refreshForSave();
    juce::ValueTree state;
    AlignReferenceController::SaveSnapshot reference;
    std::shared_ptr<const heaven::align::Session::Recording> capture;
    {
        const std::lock_guard lock(controlMutex);
        state = copyState();
        reference = alignReference.snapshotForSave();
        capture = align.captureForSave();
    }

    hostAlign::Writer audio;
    if (capture && capture->dub.size() >= 2) {
        juce::ValueTree take("AlignTake");
        take.setProperty("start", juce::String(capture->start), nullptr);
        take.setProperty("rate", int(capture->rate), nullptr);
        const auto dub = audio.add({capture, &capture->dub});
        const auto guide = audio.add({capture, &capture->guide});
        if (dub.isEmpty() || guide.isEmpty()) return;
        take.setProperty("dub", dub, nullptr);
        take.setProperty("guide", guide, nullptr);
        take.setProperty("beat", capture->timing.beat, nullptr);
        take.setProperty("beats", capture->timing.beats, nullptr);
        for (const auto& [beat, seconds] : capture->timing.sourceWarp) {
            juce::ValueTree anchor("Anchor");
            anchor.setProperty("beat", beat, nullptr);
            anchor.setProperty("seconds", seconds, nullptr);
            take.appendChild(anchor, nullptr);
        }
        state.appendChild(take, nullptr);
    }
    if (reference.metadata.isValid()) {
        const auto encoded = reference.encode(&audio);
        if (!encoded.isValid()) return;
        state.appendChild(encoded, nullptr);
    }
    if (audio.empty()) {
        if (auto xml = state.createXml()) copyXmlToBinary(*xml, data);
    } else if (auto xml = state.createXml()) {
        juce::XmlElement project(hostAlign::projectTag);
        project.addChildElement(xml.release());
        copyXmlToBinary(project, data);
        if (!audio.appendTo(data)) data.reset();
    }
}

bool Processor::restoreState(const juce::XmlElement& xml, bool withAlignTake, DecodedAlign* decoded) {
    if (!xml.hasTagName(stateType))
        return false;
    std::unique_lock<std::recursive_mutex> lock(controlMutex);
    auto restored = juce::ValueTree::fromXml(xml);
    std::array<FilterMotionSettings, 16> savedMotion{};
    const auto motionTree = restored.getChildWithName("FilterMotion");
    if (motionTree.isValid() && int(motionTree.getProperty("version", 0)) == 1) {
        for (const auto& entry : motionTree) {
            const auto index = int(entry.getProperty("index", 0));
            if (!entry.hasType("Slot") || index <= 0 || size_t(index) >= savedMotion.size()) continue;
            const auto fields = juce::StringArray::fromTokens(entry.getProperty("values").toString(), ",", {});
            FilterMotionFields packed{};
            if (fields.size() != int(packed.size())) continue;
            for (size_t i = 0; i < packed.size(); ++i) packed[i] = fields[int(i)].getFloatValue();
            savedMotion[size_t(index)] = unpackFilterMotion(packed);
        }
    }
    if (motionTree.isValid()) restored.removeChild(motionTree, nullptr);
    ModulationState savedModulation;
    const auto mods = restored.getChildWithName("Modulation");
    if (mods.getNumChildren() > int(ModulationBackend::maxModulators + ModulationBackend::maxAssignments)) return false;
    for (const auto& node : mods) {
        if (node.hasType("Modulator")) {
            Modulator m;
            m.id = uint32_t(juce::int64(node.getProperty("id", 0)));
            m.type = ModulatorType(int(node.getProperty("type", 0)));
            m.rateHz = node.getProperty("rateHz", 1.0f);
            m.sync = node.getProperty("sync", false);
            m.division = node.getProperty("division", 1.0f);
            m.phase = node.getProperty("phase", 0.0f);
            m.depth = node.getProperty("depth", 1.0f);
            m.bipolar = node.getProperty("bipolar", true);
            m.retrigger = ModulationRetrigger(int(node.getProperty("retrigger", 0)));
            m.waveform = ModulationWaveform(int(node.getProperty("waveform", 0)));
            m.shape = node.getProperty("shape", 0.5f);
            m.smoothing = node.getProperty("smoothing", 0.0f);
            savedModulation.modulators.push_back(m);
        } else if (node.hasType("Assignment")) {
            savedModulation.assignments.push_back({uint32_t(juce::int64(node.getProperty("modulatorId", 0))),
                node.getProperty("targetParameterId").toString(), float(node.getProperty("depth", 0.0f)),
                bool(node.getProperty("enabled", true))});
        } else return false;
    }
    restored.removeChild(mods, nullptr);
    Graph draft = defaultGraph(true, true), active = draft;
    const auto graphTree = restored.getChildWithName("RoutingGraph");
    const auto activeTree = restored.getChildWithName("ActiveRoutingGraph");
    // Inspect both graphs before the normal malformed-graph fallback. Never
    // silently drop or reinterpret a node with the colliding serialized type.
    const bool canonicalTypes = int(restored.getProperty(autoLevelNodeTypeProperty, -1)) == int(NodeType::autoLevel);
    restored.removeProperty(autoLevelNodeTypeProperty, nullptr);
    constexpr unsigned savedSpatialEq = 1, savedAutoLevel = 2;
    const auto savedParameterTypes = [&](int slot) {
        unsigned evidence = 0;
        const auto prefix = "fx" + juce::String(slot);
        for (const auto& child : restored) {
            if (!child.hasType("PARAM") || !child.hasProperty("value")) continue;
            const auto id = child.getProperty("id").toString();
            if (id.startsWith(prefix + "SpatialEqBand") && parameters.getParameter(id)) evidence |= savedSpatialEq;
            if (id.startsWith(prefix + "auto_level_") && parameters.getParameter(id)) evidence |= savedAutoLevel;
        }
        return evidence;
    };
    std::array<unsigned, 16> legacyTypesBySlot{};
    for (const auto& tree : {graphTree, activeTree}) {
        for (auto node : tree) {
            if (!node.hasType("Node") || int(node.getProperty("type", -1)) != int(NodeType::spatialEq)) continue;
            const int slot = routingFxSlot(uint32_t(juce::int64(node.getProperty("id", 0))));
            int type = processorRouting::savedNodeType(node);
            if (type < 0) {
                // Compact states can omit the graph payload and rely on saved
                // parameters. Inspect only the bank belonging to this FX slot.
                const auto evidence = !canonicalTypes && slot > 0 ? savedParameterTypes(slot) : 0;
                const int bareType = canonicalTypes || evidence == savedSpatialEq ? int(NodeType::spatialEq)
                    : evidence == savedAutoLevel ? int(NodeType::autoLevel) : -1;
                type = processorRouting::savedNodeType(node, bareType);
            }
            if (type < 0 || (canonicalTypes && type != int(NodeType::spatialEq))) {
                routingError = "Ambiguous saved routing node type 28 (3D EQ or Auto Level)";
                return false;
            }
            if (slot > 0) legacyTypesBySlot[size_t(slot)] |= type == int(NodeType::autoLevel) ? savedAutoLevel : savedSpatialEq;
            // Normalize the local XML copy before the graph-only decoder runs.
            // No band settings are invented; the saved PARAMs are applied below.
            if (type == int(NodeType::autoLevel)) node.setProperty("type", type, nullptr);
            else if (!node.getChildWithName("SpatialEq").isValid())
                node.addChild(juce::ValueTree("SpatialEq"), -1, nullptr);
        }
    }
    juce::String graphError;
    if (graphTree.isValid() && !decodeProcessorGraph(graphTree, draft)) {
        draft = defaultGraph(true, true);
        graphError = "Malformed saved routing draft";
    }
    if (!decodeProcessorGraph(activeTree, active) || !processorRouting::validate(active))
        active = defaultGraph(true, true);
    bool migrateSidechainBlend = !bool(activeTree.getProperty(sidechainBlendRoutingProperty, false));
    const auto savedActive = active;
    const auto validation = processorRouting::validate(draft);
    if (validation && graphError.isEmpty()) {
        active = draft;
        migrateSidechainBlend = !bool(graphTree.getProperty(sidechainBlendRoutingProperty, false));
    } else if (graphError.isEmpty()) graphError = juce::String(validation.message);

    FxSlotOwners savedOwners{};
    const bool hasOwnership = restored.hasProperty("fxSlotLineage");
    const auto isIdentity = [](const juce::String& text) {
        const juce::Uuid id(text);
        return !id.isNull() && id.toString() == text;
    };
    auto savedLineage = restored.getProperty("fxSlotLineage").toString();
    const auto rejectOwnership = [&](const char* message) {
        routingError = message;
        return false;
    };
    if (hasOwnership && !isIdentity(savedLineage))
        return rejectOwnership("Malformed FX automation lineage");
    if (!hasOwnership) savedLineage = juce::Uuid().toString();
    restored.removeProperty("fxSlotLineage", nullptr);
    for (size_t slot = 1; slot < savedOwners.size(); ++slot) {
        const juce::Identifier key("fxSlotOwner" + juce::String(int(slot)));
        if (!restored.hasProperty(key)) continue;
        const auto text = restored.getProperty(key).toString();
        const auto typeText = text.upToFirstOccurrenceOf(":", false, false);
        const auto identity = text.fromFirstOccurrenceOf(":", false, false);
        const int type = typeText.getIntValue();
        if (!hasOwnership || typeText != juce::String(type) || type < 0 || type > 255
            || !processorRouting::isEffect(NodeType(type)) || !isIdentity(identity))
            return rejectOwnership("Malformed FX automation slot owner");
        auto ownerType = NodeType(type);
        if (ownerType == NodeType::spatialEq && !canonicalTypes) {
            // An owner can outlive its node; then only the saved bank can
            // identify the legacy effect type.
            const auto evidence = legacyTypesBySlot[slot] != 0 ? legacyTypesBySlot[slot] : savedParameterTypes(int(slot));
            if (evidence == savedAutoLevel) ownerType = NodeType::autoLevel;
            else if (evidence != savedSpatialEq) return rejectOwnership("Ambiguous saved FX automation owner type 28");
        }
        savedOwners[slot] = {identity, ownerType};
        restored.removeProperty(key, nullptr);
    }
    for (const auto& node : active.nodes) {
        const int slot = processorRouting::fxSlot(node.id);
        if (slot <= 0 || !processorRouting::isEffect(node.type)) continue;
        auto& owner = savedOwners[size_t(slot)];
        if (!hasOwnership) owner = {juce::Uuid().toString(), node.type};
        else if (owner.identity.isEmpty() || owner.type != node.type)
            return rejectOwnership("Saved routing does not match its FX automation owners");
    }
    if (!hasOwnership) {
        // Old saves have no deletion history. Reserve IDs that can still be
        // seen in the saved running graph, even if the saved draft omits them.
        for (const auto& node : savedActive.nodes) {
            const int slot = processorRouting::fxSlot(node.id);
            if (slot > 0 && processorRouting::isEffect(node.type) && savedOwners[size_t(slot)].identity.isEmpty())
                savedOwners[size_t(slot)] = {juce::Uuid().toString(), node.type};
        }
    }
    juce::String modulationError;
    if (!setModulationState(savedModulation, modulationError)) return false;
    auto layout = restored.getChildWithName("RoutingLayout").createCopy();
    if (!layout.isValid()) layout = juce::ValueTree("RoutingLayout");
    restored.removeChild(graphTree, nullptr);
    restored.removeChild(activeTree, nullptr);
    restored.removeChild(restored.getChildWithName("RoutingLayout"), nullptr);
    // Index the saved children once. The first matching child wins, exactly
    // as ValueTree::getChildWithProperty did before this lookup was indexed.
    std::map<juce::String, juce::ValueTree> savedParameters;
    for (const auto& child : restored)
        if (child.hasProperty("id")) savedParameters.emplace(child.getProperty("id").toString(), child);
    const auto hasSavedParameter = [&](const juce::String& id) {
        return savedParameters.find(id) != savedParameters.end();
    };
    bool hasLegacyVoices = false;
    for (size_t i = 11; i < 43; ++i)
        hasLegacyVoices = hasLegacyVoices || hasSavedParameter(parameterIds[i]);
    bool hasPresenceState = false;
    for (size_t slot = 0; slot < 8; ++slot)
        hasPresenceState = hasPresenceState || hasSavedParameter(voicePresentParameterId(slot));
    const bool legacyVoices = hasLegacyVoices && !hasPresenceState;
    // Missing appended params must not inherit this instance's previous settings.
    bool hasAdvancedState = false;
    for (size_t i = 10; i < 94; ++i)
        if (i < 43 || i >= 46)
            hasAdvancedState = hasAdvancedState || hasSavedParameter(parameterIds[i]);
    for (size_t i = 0; i < parameterIds.size(); ++i) {
        const auto* id = parameterIds[i];
        if (!hasSavedParameter(id)) {
            const auto* parameter = rangedParameters[i];
            juce::ValueTree missing("PARAM");
            missing.setProperty("id", id, nullptr);
            float initial = i >= 86 && i < 94 && legacyVoices
                ? (i < 90 ? 1.0f : 0.0f)
                : parameter->convertFrom0to1(parameter->getDefaultValue());
            // An older partial session used enabled defaults for these three switches.
            // This fallback is for restore only; a fresh instance starts clean.
            if (i >= 5 && i <= 7) initial = 1.0f;
            // A graph-only state can predate fixed FX automation. Seed missing
            // controls from its runnable nodes rather than losing their edits.
            if (graphTree.isValid() && ((i >= 43 && i < 46) || (i >= 94 && i < 139))) {
                const size_t slot = i < 46 ? 0 : 1 + (i - 94) / 3;
                const size_t field = i < 46 ? i - 43 : (i - 94) % 3;
                for (const auto& node : active.nodes)
                    if (processorRouting::isEffect(node.type) && processorRouting::fxSlot(node.id) == int(slot))
                        initial = field == 0 ? (node.enabled ? 1.0f : 0.0f)
                            : 100 * (field == 1 ? node.mix : node.motion);
            }

            if (graphTree.isValid() && i >= 139 && i < originalParameterCount) {
                const size_t slot = 1 + (i - 139) / toneParametersPerSlot;
                const size_t field = (i - 139) % toneParametersPerSlot;
                for (const auto& node : active.nodes)
                    if (processorRouting::isEffect(node.type) && node.type != NodeType::chorale
                        && processorRouting::fxSlot(node.id) == int(slot))
                        initial = processorToneValues(node)[field];
            }
            if (graphTree.isValid() && i >= waveExtraParameterStart && i < waveQualityParameterStart) {
                const size_t slot = 1 + (i - waveExtraParameterStart) / 2;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::waveshaper && processorRouting::fxSlot(node.id) == int(slot))
                        initial = (i - waveExtraParameterStart) % 2 == 0
                            ? (node.waveshaper.raw ? 1.0f : 0.0f) : node.waveshaper.shapeAmount * 100;
            }
            if (graphTree.isValid() && i >= waveQualityParameterStart && i < waveLevelMatchParameterStart) {
                const size_t slot = 1 + i - waveQualityParameterStart;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::waveshaper && processorRouting::fxSlot(node.id) == int(slot))
                        initial = float(node.waveshaper.quality);
            }
            if (graphTree.isValid() && i >= waveLevelMatchParameterStart && i < localMixParameterStart) {
                const size_t slot = 1 + i - waveLevelMatchParameterStart;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::waveshaper && processorRouting::fxSlot(node.id) == int(slot))
                        initial = node.waveshaper.levelMatch ? 1.0f : 0.0f;
            }
            if (graphTree.isValid() && i >= localMixParameterStart && i < waveAlgorithmParameterStart) {
                const auto id = uint32_t(200 + i - localMixParameterStart);
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::mix && !node.mainControls && node.id == id)
                        initial = node.mix * 100;
            }
            // Older three-shape sessions stay in Follow Legacy mode. A graph-only
            // expanded curve can seed the new selector without remapping old automation.
            if (graphTree.isValid() && i >= waveAlgorithmParameterStart && i < creativeParameterStart) {
                const size_t slot = 1 + i - waveAlgorithmParameterStart;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::waveshaper && processorRouting::fxSlot(node.id) == int(slot)
                        && node.waveshaper.shape > 2)
                        initial = float(node.waveshaper.shape + 1);
            }
            if (graphTree.isValid() && i >= creativeParameterStart && i < utilityParameterStart) {
                const size_t offset = i - creativeParameterStart;
                const bool legacy = offset < 15 * legacyCreativeParameterCount;
                const size_t width = legacy ? legacyCreativeParameterCount : releasedCreativeParameterCount - legacyCreativeParameterCount;
                const size_t relative = legacy ? offset : offset - 15 * legacyCreativeParameterCount;
                const size_t slot = 1 + relative / width;
                const size_t field = relative % width + (legacy ? 0 : legacyCreativeParameterCount);
                for (const auto& node : active.nodes)
                    if (isCreativeEffect(node.type) && processorRouting::fxSlot(node.id) == int(slot))
                        initial = node.creative.values[field];
            }
            if (graphTree.isValid() && i >= newCreativeParameterStart && i < spectralMorphParameterStart) {
                const size_t width = preGlitchCreativeParameterCount - releasedCreativeParameterCount;
                const size_t slot = 1 + (i - newCreativeParameterStart) / width;
                const size_t field = releasedCreativeParameterCount + (i - newCreativeParameterStart) % width;
                for (const auto& node : active.nodes)
                    if (isCreativeEffect(node.type) && processorRouting::fxSlot(node.id) == int(slot))
                        initial = node.creative.values[field];
            }
            if (i >= spectralMorphParameterStart && i < stereoMonoParameterStart) {
                const size_t slot = 1 + (i - spectralMorphParameterStart) / spectralMorphParameterCount;
                const size_t field = (i - spectralMorphParameterStart) % spectralMorphParameterCount;
                initial = spectralMorphParameters[field].initial;
                for (const auto& node : active.nodes) if (node.type == NodeType::spectralMorph && routingFxSlot(node.id) == int(slot))
                    initial = spectralMorphValues(node.spectralMorph)[field];
            }
            if (i >= stereoMonoParameterStart && i < vocalGlitchParameterStart) {
                initial = 0;
                for (const auto& node : draft.nodes)
                    if (node.type == NodeType::stereo && processorRouting::fxSlot(node.id) == int(i - stereoMonoParameterStart + 1))
                        initial = node.monoAudition ? 1.f : 0.f;
            }
            if (i >= vocalGlitchParameterStart && i < sidechainBlendParameterIndex) {
                const size_t offset = i - vocalGlitchParameterStart;
                const size_t slot = 1 + offset / vocalGlitchParameterCount;
                const size_t field = preGlitchCreativeParameterCount + offset % vocalGlitchParameterCount;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::vocalGlitch && processorRouting::fxSlot(node.id) == int(slot))
                        initial = node.creative.values[field];
            }
            if (graphTree.isValid() && i >= utilityParameterStart && i < newCreativeParameterStart) {
                const size_t slot = 1 + (i - utilityParameterStart) / legacyUtilityParameterCount;
                const size_t field = (i - utilityParameterStart) % legacyUtilityParameterCount;
                for (const auto& node : active.nodes)
                    if (isUtilityEffect(node.type) && node.type != NodeType::autoLevel && processorRouting::fxSlot(node.id) == int(slot))
                        initial = node.utility.values[field];
            }
            if (i >= tuneParameterStart && i < realVoiceParameterStart) {
                const auto offset = i - tuneParameterStart;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::tune && routingFxSlot(node.id) == int(1 + offset / tuneParameterCount))
                        initial = node.creative.values[preTuneCreativeParameterCount + offset % tuneParameterCount];
            } else if (i >= crossoverSlopeParameterStart && i < tuneParameterStart) {
                const auto slot = 1 + i - crossoverSlopeParameterStart;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::crossover && routingFxSlot(node.id) == int(slot))
                        initial = float(node.crossoverSlope);
            }
            if (i >= autoLevelParameterStart && i < crossoverSlopeParameterStart) {
                const auto offset = i - autoLevelParameterStart;
                const size_t slot = 1 + offset / autoLevelParameterCount;
                const size_t field = legacyUtilityParameterCount + offset % autoLevelParameterCount;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::autoLevel && processorRouting::fxSlot(node.id) == int(slot))
                        initial = node.utility.values[field];
            }
            if (i == sidechainBlendParameterIndex)
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::sidechainBlend) initial = node.mix * 100;
            if (i >= spatialEqParameterStart && i < spatialEqSlopeParameterStart) {
                const auto offset = i - spatialEqParameterStart;
                const auto slot = 1 + offset / spatialEqParametersPerSlot;
                const auto band = (offset % spatialEqParametersPerSlot) / spatialEqFieldsPerBand;
                const auto field = offset % spatialEqFieldsPerBand;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::spatialEq && routingFxSlot(node.id) == int(slot))
                        initial = processorRouting::spatialEqBandValues(node.spatialEq.bands[band])[field];
            }
            if (i >= spatialEqSlopeParameterStart && i < spatialEqDynamicParameterStart) {
                const auto offset = i - spatialEqSlopeParameterStart;
                const auto slot = 1 + offset / SpatialEqSettings::bandCount;
                const auto band = offset % SpatialEqSettings::bandCount;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::spatialEq && routingFxSlot(node.id) == int(slot))
                        initial = float(processorRouting::spatialEqSlopeIndex(float(node.spatialEq.bands[band].slopeDbPerOctave)));
            }
            if (i >= spatialEqDynamicParameterStart && i < fxVolumeMatchParameterStart) {
                const auto offset = i - spatialEqDynamicParameterStart;
                const auto slot = 1 + offset / spatialEqDynamicParametersPerSlot;
                const auto band = (offset % spatialEqDynamicParametersPerSlot) / spatialEqDynamicFieldsPerBand;
                const auto field = offset % spatialEqDynamicFieldsPerBand;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::spatialEq && routingFxSlot(node.id) == int(slot))
                        initial = processorRouting::spatialEqDynamicValues(node.spatialEq.bands[band])[field];
            }
            if (i >= harmonicsParameterStart) {
                const auto offset = i - harmonicsParameterStart;
                const bool legacy = offset < 15 * legacyHarmonicsParameterCount;
                const auto rangeOffset = legacy ? 0 : offset - 15 * legacyHarmonicsParameterCount;
                const auto slot = 1 + (legacy ? offset / legacyHarmonicsParameterCount : rangeOffset / 2);
                const auto field = legacy ? offset % legacyHarmonicsParameterCount : legacyHarmonicsParameterCount + rangeOffset % 2;
                for (const auto& node : active.nodes)
                    if (node.type == NodeType::harmonics && routingFxSlot(node.id) == int(slot))
                        initial = harmonicsBound(field, node.harmonics.values[field]);
            }
            initial = parameter->convertFrom0to1(parameter->convertTo0to1(initial));
            missing.setProperty("value", initial, nullptr);
            restored.addChild(missing, -1, nullptr);
            savedParameters.emplace(id, missing);
        }
    }
    const bool initialized = legacyVoices
        || static_cast<bool>(restored.getProperty("advancedInitialized", hasAdvancedState));
    const int restoredSkin = int(restored.getProperty("skin",
        static_cast<bool>(restored.getProperty(themeProperty, false)) ? 1 : 0));
    skin.store(int(themeFromInt(restoredSkin)), std::memory_order_relaxed);
#if JucePlugin_Enable_ARA
    araMode.store(bool(restored.getProperty("araMode", false)));
    araDiscoverySignature.clear(); araDiscoveryStatus.clear(); araDiscoverySynced = false;
    otherAraVoiceModes = uint8_t(int(restored.getProperty("otherAraVoiceModes", 0)) & 255);
    otherAraEnabledVoices = uint8_t(int(restored.getProperty("otherAraEnabledVoices", 0)) & 255);
    araOwnerId = restored.getProperty("araOwnerId", araOwnerId).toString();
    araModeExplicit = bool(restored.getProperty("araModeExplicit", false));
#endif
    align.setMix(std::clamp(float(double(restored.getProperty("alignMix", 1.0))), 0.f, 1.f));
    align.setUseAligned(bool(restored.getProperty("alignAligned", false)));
    const auto alignSettings = heaven::align::settingsFromSpec(restored.getProperty("alignSettings", {}).toString().toStdString());
    const auto take = restored.getChildWithName("AlignTake");
    const auto reference = restored.getChildWithName("AlignReference");
    uint8_t legacyRecorded = 0;
    if (withAlignTake) {
        stopAlignAudition();
        alignReference.restore(reference, decoded ? &decoded->lanes : nullptr);
#if JucePlugin_Enable_ARA
        alignReference.setHostMode(araMode.load());
#else
        alignReference.setHostMode(false);
#endif
        std::array<heaven::align::ReferenceLane, 8> lanes;
        auto revision = std::numeric_limits<uint64_t>::max();
        if (alignReference.copyVoiceLanes(revision, lanes)) {
            for (size_t slot = 0; slot < lanes.size(); ++slot) {
                if (lanes[slot].empty() || xml.getChildByAttribute("id", voiceRealModeParameterId(slot))) continue;
                savedParameters.at(voiceRealModeParameterId(slot)).setProperty("value", 1, nullptr);
                legacyRecorded |= uint8_t(1u << slot);
            }
        }
        alignPlaybackRevision = std::numeric_limits<uint64_t>::max();
        alignPlaybackGeneration.fetch_add(1, std::memory_order_release);
        std::vector<float> dub, guide;
        const auto rate = int(take.getProperty("rate", 48000));
        if (decoded) {
            dub = std::move(decoded->dub);
            guide = std::move(decoded->guide);
        } else if (take.isValid() && rate > 0) {
            if (!decodeAlignSamples(take.getProperty("dub").toString(), dub)
                || !decodeAlignSamples(take.getProperty("guide").toString(), guide)) {
                dub.clear();
                guide.clear();
            }
        }
        heaven::align::Session::CaptureTiming timing;
        timing.beat = double(take.getProperty("beat", 0.0));
        timing.beats = double(take.getProperty("beats", 0.0));
        for (const auto& anchor : take) {
            if (!anchor.hasType("Anchor") || timing.sourceWarp.size() >= 8192) break;
            const double beat = double(anchor.getProperty("beat", 0.0));
            const double seconds = double(anchor.getProperty("seconds", 0.0));
            if (std::isfinite(beat) && std::isfinite(seconds) && beat > 0.0 && beat < timing.beats && seconds > 0.0
                && rate > 0 && seconds < double(dub.size()) / rate
                && (timing.sourceWarp.empty() || (beat > timing.sourceWarp.back().first
                    && seconds > timing.sourceWarp.back().second)))
                timing.sourceWarp.emplace_back(beat, seconds);
        }
        align.restoreProject(alignSettings, std::move(dub), std::move(guide),
            take.getProperty("start").toString().getLargeIntValue(), rate > 0 ? unsigned(rate) : 0u, std::move(timing));
    } else {
        align.setSettings(alignSettings);
    }
    if (take.isValid()) restored.removeChild(take, nullptr);
    if (reference.isValid()) restored.removeChild(reference, nullptr);
    const double motion = double(restored.getProperty("motionPercent", defaultMotionPercent));
    motionPercent.store(std::isfinite(motion) ? std::clamp(motion, 0.0, 100.0) : defaultMotionPercent, std::memory_order_relaxed);
    advancedVisible.store(static_cast<bool>(restored.getProperty("advancedVisible", false)), std::memory_order_relaxed);
    const auto loadTrim = [&](const juce::Identifier& key) {
        const auto db = float(restored.getProperty(key, volume_match::clear));
        return std::isfinite(db) && db >= -volume_match::maximumCutDb && db <= volume_match::maximumBoostDb
            ? db : volume_match::clear;
    };
    masterMatch.send(loadTrim("masterGainMatchTrimDb"));
    for (size_t slot = 0; slot < fxMatches.size(); ++slot)
        fxMatches[slot].send(loadTrim(juce::String(fxVolumeMatchParameterId(slot)) + "TrimDb"));
    parameters.replaceState(restored);
    for (size_t slot = 1; slot < savedMotion.size(); ++slot) writeFilterMotion(slot, savedMotion[slot]);
    advancedInitialized.store(initialized, std::memory_order_relaxed);
    pitchEngineMode.store(int(restored.getProperty("pitchEngine", 0)) == int(PitchEngineMode::variableDelay)
        ? PitchEngineMode::variableDelay : PitchEngineMode::spectral, std::memory_order_relaxed);
    // Pre-blend patches (including generated factory graphs) opt into a safe
    // insertion. A new save with the node deliberately removed stays as saved.
    if (migrateSidechainBlend) processorRouting::insertSidechainBlend(active);
    active = removeLegacySumNodes(active);
    for (const uint32_t id : {16u, 17u}) {
        if (active.nodes.size() < RoutingExecutor::maxNodes &&
            std::none_of(active.nodes.begin(), active.nodes.end(), [id](const auto& n) { return n.id == id; }))
            active.nodes.push_back({id, NodeType::output});
    }
    if (!processorRouting::validate(active)) active = defaultGraph(true, true);
    routingDraft = active;
    for (size_t slot = 0; slot < 8; ++slot)
        if ((legacyRecorded & (1u << slot)) != 0
            && std::none_of(routingDraft.nodes.begin(), routingDraft.nodes.end(), [slot](const auto& node) {
                return node.type == NodeType::voice && node.voiceSlot == int(slot);
            }))
            reconnectVoice(routingDraft, slot, true);
    if (processorRouting::validate(routingDraft)) active = routingDraft;
    else routingDraft = active;
    fxSlotOwners = std::move(savedOwners);
    fxSlotLineage = std::move(savedLineage);
    ++routingStateRevision;
    routingLayout = std::move(layout);
    routingError = graphError;
    const auto runtimeGraph = processingGraph(active);
    const auto requirements = processingRequirements(runtimeGraph);
    const bool wasPending = restartPending;
    restartPending = prepared && latencyDiffers(requirements);
    if (!restartPending) {
        if (prepared) {
            const auto requested = applyProcessingGraph(runtimeGraph, requirements);
            if (!requested) { routingError = juce::String(requested.message); return false; }
        }
        routingActive = std::move(active);
    }
    const bool requestActivation = restartPending && !wasPending;
    lock.unlock();
    if (requestActivation)
        updateHostDisplay(ChangeDetails{}.withLatencyChanged(true));
    return true;
}

void Processor::setStateInformation(const void* data, int size) {
    loadHostState(data, size);
}

bool Processor::loadHostState(const void* data, int size) {
    auto xml = data && size > 8 ? getXmlFromBinary(data, size) : nullptr;
    if (!xml) return false;
    if (!xml->hasTagName(hostAlign::projectTag)) return restoreState(*xml, true);
    const auto* state = xml->getFirstChildElement();
    if (!state || state->getNextElement() || !state->hasTagName(stateType)) return false;

    hostAlign::Reader audio;
    if (!audio.open(data, static_cast<size_t>(size))) return false;
    DecodedAlign decoded;
    if (const auto* element = state->getChildByName("AlignReference")) {
        const auto reference = juce::ValueTree::fromXml(*element);
        for (size_t i = 0; i < decoded.lanes.size(); ++i) {
            const auto lane = reference.getChildWithName(AlignReferenceController::savedLaneType(i));
            if (lane.isValid() && !heaven::align::ReferenceStore::decodeProjectLane(
                    lane, decoded.lanes[i], [&](const auto& key) { return audio.get(key); })) return false;
        }
    }
    if (const auto* take = state->getChildByName("AlignTake")) {
        const auto dub = audio.get(take->getStringAttribute("dub"));
        const auto guide = audio.get(take->getStringAttribute("guide"));
        const auto rate = take->getIntAttribute("rate");
        if (!dub || !guide || rate <= 0 || dub->size() != guide->size() || dub->size() < 2
            || dub->size() > heaven::align::Session::kMaxCaptureSeconds * rate) return false;
        decoded.dub = *dub;
        decoded.guide = *guide;
    }
    return audio.allUsed() && restoreState(*state, true, &decoded);
}

juce::String Processor::settingsText() {
    return copyState().createXml()->toString();
}

bool Processor::pasteSettings(const juce::String& text) {
    const auto xml = juce::parseXML(text);
    if (!xml || !restoreState(*xml, false))
        return false;
    updateHostDisplay(ChangeDetails{}.withProgramChanged(true).withNonParameterStateChanged(true));
    return true;
}

void Processor::setSkin(int requested) {
    const int next = int(themeFromInt(requested));
    if (skin.exchange(next, std::memory_order_relaxed) != next)
        updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void Processor::setPitchEngineMode(PitchEngineMode mode) {
    if (mode != PitchEngineMode::variableDelay) mode = PitchEngineMode::spectral;
    if (pitchEngineMode.exchange(mode, std::memory_order_relaxed) != mode)
        updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void Processor::setMotionPercent(double requested) {
    const double next = std::isfinite(requested) ? std::clamp(requested, 0.0, 100.0) : defaultMotionPercent;
    if (motionPercent.exchange(next, std::memory_order_relaxed) != next)
        updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void Processor::setFlash(bool enabled) {
    setSkin(enabled ? 1 : 0);
}

void Processor::setParameterValue(const char* id, float value) {
    auto* parameter = parameters.getParameter(id);
    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    parameter->endChangeGesture();
}

bool Processor::isVoiceReal(size_t slot) const noexcept {
    return slot < 8 && values[realVoiceParameterIndex(slot, 9)]->load(std::memory_order_relaxed) >= .5f;
}

void Processor::setVoiceReal(size_t slot, bool real) {
    if (slot >= 8) return;
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        setParameterValue(voiceRealModeParameterId(slot), real ? 1.f : 0.f);
        if (real) {
            auto graph = routingDraft;
            reconnectVoice(graph, slot, true);
            if (graph.nodes.size() != routingDraft.nodes.size() || graph.links.size() != routingDraft.links.size()) {
                juce::String error;
                setRoutingGraphLocked(graph, error);
            }
        }
        requestActivation = prepared && latencyDiffers(processingRequirements(processingGraph(routingDraft)));
    }
    if (requestActivation) updateHostDisplay(ChangeDetails{}.withLatencyChanged(true));
}

void Processor::activateRecordedVoice(size_t slot) {
    if (slot >= 8) return;
    setParameterValue(voiceRealParameterId(slot, 0), 1.f);
    setVoiceReal(slot, true);
}

void Processor::activateFakeVoice(size_t slot) {
    if (slot >= 8) return;
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        setAdvancedEnabled(true);
        setParameterValue(voiceParameterId(slot, size_t(0)), 1.f);
        setParameterValue(voicePresentParameterId(slot), 1.f);
        auto graph = routingDraft;
        reconnectVoice(graph, slot, true);
        juce::String error;
        setRoutingGraphLocked(graph, error);
        requestActivation = restartPending;
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true).withLatencyChanged(requestActivation));
}

void Processor::resetVoicesToBasic() {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    const auto basic = basicVoiceSettings(values[2]->load(std::memory_order_relaxed) * 0.01f);
    for (size_t v = 0; v < basic.size(); ++v) {
        const auto& voice = basic[v];
        const std::array<float, 8> fields{voice.enabled ? 1.0f : 0.0f, voice.gainDb, voice.pan,
            voice.delayMs, voice.detuneCents, voice.formantSemitones, voice.depth, voice.rateHz};
        for (size_t f = 0; f < fields.size(); ++f)
            setParameterValue(voiceParameterId(v, f), fields[f]);
        setParameterValue(voicePitchParameterId(v), 0);
        setParameterValue(voicePresentParameterId(v), v < 2 ? 1.0f : 0.0f);
        if (v < 2) reconnectVoice(routingDraft, v);
        else if (!isVoiceReal(v)) disconnectVoiceLocked(v);
    }
    juce::String error;
    setRoutingGraphLocked(routingDraft, error);
    advancedInitialized.store(true, std::memory_order_relaxed);
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void Processor::setAdvancedEnabled(bool enabled) {
    if (enabled && !advancedInitialized.load(std::memory_order_relaxed))
        resetVoicesToBasic();
    setParameterValue("advancedOn", enabled ? 1.0f : 0.0f);
}

void Processor::setAdvancedVisible(bool visible) {
    if (advancedVisible.exchange(visible, std::memory_order_relaxed) != visible)
        updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void Processor::resetParameters() {
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        for (const auto* id : parameterIds) {
            auto* parameter = parameters.getParameter(id);
            parameter->beginChangeGesture();
            parameter->setValueNotifyingHost(parameter->getDefaultValue());
            parameter->endChangeGesture();
        }
        masterMatch.send(volume_match::clear);
        for (auto& match : fxMatches) match.send(volume_match::clear);
        for (size_t slot = 1; slot < filterMotionState.size(); ++slot) writeFilterMotion(slot, {});
        routingLayout = juce::ValueTree("RoutingLayout");
        juce::String error;
        setModulationState({}, error);
        endModulationAssignment();
        setRoutingGraphLocked(defaultGraph(false, true), error);
        advancedInitialized.store(false, std::memory_order_relaxed);
        requestActivation = restartPending;
    }
    if (requestActivation)
        updateHostDisplay(ChangeDetails{}.withLatencyChanged(true));
}

void Processor::timerCallback() {
    alignReference.tick();
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
#if JucePlugin_Enable_ARA
        if (isEditorView() || isPlaybackRenderer()) {
            registerAraOwner();
            if (!araModeExplicit && !araMode.load()) setAraMode(true, false);
        }
#endif
        if (!prepared
#if JucePlugin_Enable_ARA
            && !isEditorView()
#endif
        ) return;
        alignPlaybackExchange.collect();
        const double playbackTempo = hostTempo.load(std::memory_order_relaxed);
        if (playbackTempo != alignPlaybackTempo || processingSampleRate != alignPlaybackRate)
            alignPlaybackRevision = std::numeric_limits<uint64_t>::max();
#if JucePlugin_Enable_ARA
        if (araMode.load()) syncAraDocument();
        const auto availableIds = araMode.load() ? araPlaybackIds() : std::vector<std::string>{};
        const auto documentIds = araMode.load() ? araOwnedDocumentIds() : std::vector<std::string>{};
        const auto guideIds = araMode.load() ? araDocumentIds(true) : std::vector<std::string>{};
        if (guideIds != araPreviousGuideIds) {
            araPreviousGuideIds = guideIds;
            alignReference.invalidateHostGuide();
        }
        if (documentIds != araPreviousDocumentIds) {
            araPreviousDocumentIds = documentIds;
            alignPlaybackRevision = std::numeric_limits<uint64_t>::max();
        }
        uint8_t activeModes = 0;
        for (size_t slot = 0; slot < 8; ++slot)
            if (isVoiceReal(slot)) activeModes |= uint8_t(1u << slot);
        if (araMode.load() && activeModes != previousAraVoiceModes) {
            alignPlaybackRevision = std::numeric_limits<uint64_t>::max();
            previousAraVoiceModes = activeModes;
        }
        if (availableIds != araPreviousIds) {
            araPreviousIds = availableIds;
            alignPlaybackRevision = std::numeric_limits<uint64_t>::max();
        }
#endif
        std::array<heaven::align::ReferenceLane, 8> lanes;
        heaven::align::TempoMap tempo;
        if (alignReference.copyVoiceLanes(alignPlaybackRevision, lanes, &tempo)) {
            std::array<heaven::align::ReferenceLane, 8> auditionLanes;
#if JucePlugin_Enable_ARA
            const bool hostMode = araMode.load() && (isPlaybackRenderer() || isEditorView());
            if (hostMode) auditionLanes = lanes;
            std::vector<std::string> attached;
            heaven::align::ReferenceLane remoteClips;
            for (size_t slot = 0; slot < lanes.size(); ++slot) {
                auto& lane = lanes[slot];
                std::erase_if(lane, [&](const auto& clip) {
                    const bool hostClip = clip.id.starts_with("ara-");
                    const bool local = std::binary_search(availableIds.begin(), availableIds.end(), clip.id);
                    const bool validDub = bool(activeModes & (1u << slot)) && hostClip && local;
                    if (hostMode && validDub) attached.push_back(clip.id);
                    if (hostMode && !local && clip.id.starts_with("ara-dub-")
                        && std::binary_search(documentIds.begin(), documentIds.end(), clip.id)) remoteClips.push_back(clip);
                    return hostMode ? !validDub : hostClip;
                });
            }
            configureAraReplacement(attached);
#endif
            alignPlaybackTempo = playbackTempo;
            alignPlaybackRate = processingSampleRate;
            const auto generation = alignPlaybackGeneration.fetch_add(1, std::memory_order_relaxed) + 1;
            const auto rate = processingSampleRate;
            alignPlaybackWorker.addJob([this, lanes = std::move(lanes), auditionLanes = std::move(auditionLanes), tempo = std::move(tempo), generation, rate, playbackTempo
#if JucePlugin_Enable_ARA
                , remoteClips = std::move(remoteClips), hostMode
#endif
            ] {
                try {
                    auto result = AlignPlayback::render(lanes, rate, playbackTempo, &tempo);
                    if (result && std::any_of(auditionLanes.begin(), auditionLanes.end(), [](const auto& lane) { return !lane.empty(); }))
                        result->auditionPlayback = AlignPlayback::render(auditionLanes, rate, playbackTempo, &tempo);
#if JucePlugin_Enable_ARA
                    if (hostMode && alignPlaybackGeneration.load(std::memory_order_acquire) == generation) {
                        std::vector<AraPublication> publications;
                        const auto secondsAt = [&](double beat) { return tempo.observations().empty() ? beat * 60.0 / playbackTempo : tempo.secondsAt(beat); };
                        for (const auto& clip : remoteClips) {
                            auto [left, right] = heaven::align::renderReferenceStereo({clip}, clip.beat, clip.beat + clip.beats, unsigned(rate), secondsAt);
                            if (left.empty() || left.size() != right.size()) {
                                publications.push_back({clip.id, rate, {}, {}, 0});
                                continue;
                            }
                            uint64_t fingerprint = 14695981039346656037ull;
                            for (const auto* channel : {&left, &right}) for (const float sample : *channel) {
                                fingerprint ^= std::bit_cast<uint32_t>(sample); fingerprint *= 1099511628211ull;
                            }
                            publications.push_back({clip.id, rate, std::move(left), std::move(right), fingerprint});
                        }
                        std::lock_guard lock(araPublicationMutex);
                        if (alignPlaybackGeneration.load(std::memory_order_acquire) == generation) {
                            araPendingPublications = std::move(publications);
                            araPublicationGeneration = generation;
                        }
                    }
#endif
                    if (result && alignPlaybackGeneration.load(std::memory_order_acquire) == generation) {
                        result->generation = generation;
                        alignPlaybackExchange.publish(std::move(result));
                    }
                } catch (const std::exception&) {
                    // A failed render leaves assigned voices silent, never stale.
                }
            });
        }
#if JucePlugin_Enable_ARA
        flushAraPublications();
#endif
        if (!prepared) return;
        engine.collectRetiredGraphs();
        const auto graph = processingGraph(routingDraft);
        const auto requirements = processingRequirements(graph);
        if (latencyDiffers(requirements)) {
            requestActivation = !restartPending;
            restartPending = true;
        } else if (restartPending) {
            // A second toggle can cancel a latency change before the host acts.
            juce::String error;
            setRoutingGraphLocked(routingDraft, error);
        } else if (requirements.latencyEffects != activeRequirements.latencyEffects) {
            // Parallel latency-bearing effects can change without changing PDC.
            const auto result = applyProcessingGraph(graph, requirements);
            if (!result) routingError = juce::String(result.message);
        }
    }
    if (requestActivation)
        updateHostDisplay(ChangeDetails{}.withLatencyChanged(true));
}

Graph Processor::processingGraph(Graph graph, const Graph* previous) const {
    const bool hasSidechainBus = getChannelCountOfBus(true, 1) > 0;
    for (auto& node : graph.nodes) {
        // A disabled host bus cannot activate a custom wet branch. A configured
        // bus is kept in the plan regardless of its audio or the automated mix.
        if (node.type == NodeType::sidechainBlend && !hasSidechainBus) node.enabled = false;
        const bool ownsLatencyInsert = std::any_of(graph.nodes.begin(), graph.nodes.end(), [&](const auto& child) {
            return child.wetOwner == node.id && routingDeclaredLatency(child.type) != 0;
        });
        if (routingDeclaredLatency(node.type) == 0 && !ownsLatencyInsert) continue;
        const auto slot = routingFxSlot(node.id);
        if (slot < 0) continue;
        if (previous && std::none_of(previous->nodes.begin(), previous->nodes.end(), [&](const auto& old) {
                return old.id == node.id && old.type == node.type && old.enabled == node.enabled;
            })) continue; // Newly added nodes and explicit graph edits initialize their slot below.
        const size_t on = slot == 0 ? 43u : 94u + (size_t(slot) - 1) * 3;
        node.enabled = values[on]->load(std::memory_order_relaxed) >= .5f;
    }
    for (auto& child : graph.nodes) if (child.wetOwner && routingDeclaredLatency(child.type) != 0) {
        const auto parent = std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const auto& node) {
            return node.id == child.wetOwner;
        });
        if (parent != graph.nodes.end() && !parent->enabled) child.enabled = false;
    }
    return graph;
}

std::optional<AlignTuneSnapshot> Processor::alignTuneSnapshot() const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    const auto& accepted = prepared ? routingActive : routingDraft;
    if (std::none_of(accepted.nodes.begin(), accepted.nodes.end(), [](const auto& node) {
        return node.type == NodeType::tune;
    })) return {};

    const auto graph = processingGraph(accepted);
    const auto reachable = processingRequirements(graph).latencyEffects;
    std::array<std::optional<bool>, RoutingExecutor::maxNodes> fed{};
    const auto findNode = [&](uint32_t id) {
        return std::find_if(graph.nodes.begin(), graph.nodes.end(), [id](const auto& node) { return node.id == id; });
    };
    const auto receivesSource = [&](auto&& walk, const RoutingNode& node) -> bool {
        if (node.type == NodeType::lead || node.type == NodeType::voice || node.type == NodeType::sidechain)
            return true;
        auto& cached = fed[size_t(&node - graph.nodes.data())];
        if (cached.has_value()) return *cached;

        if (node.wetOwner) {
            // Wet In and legacy single inserts are fed by the owner's input.
            const auto owner = findNode(node.wetOwner);
            const bool legacyInsert = std::none_of(graph.nodes.begin(), graph.nodes.end(), [&](const auto& child) {
                return child.wetOwner == node.wetOwner && child.type == NodeType::wetInput;
            });
            if (node.type == NodeType::wetInput || legacyInsert) {
                cached = owner != graph.nodes.end() && owner->enabled && walk(walk, *owner);
                return *cached;
            }
        }

        cached = std::any_of(graph.links.begin(), graph.links.end(), [&](const auto& link) {
            if (link.destination != node.id || !routingUsesInput(node, link.inputPin)) return false;
            const auto source = findNode(link.source);
            if (source == graph.nodes.end() || source->wetOwner != node.wetOwner) return false;
            if (source->type == NodeType::crossover && !source->enabled && link.sourcePin != 0) return false;
            return walk(walk, *source);
        });
        return *cached;
    };
    // The node sequence is append order and is serialized in that order.
    // FX slots can be recycled, so neither slot number nor name encodes age.
    for (const auto& node : graph.nodes) {
        if (node.type != NodeType::tune || !node.enabled) continue;
        const int slot = routingFxSlot(node.id);
        if (slot <= 0 || !(reachable & (1u << slot))) continue;
        const auto fxBase = 94 + size_t(slot - 1) * 3;
        const auto mix = values[fxBase + 1]->load(std::memory_order_relaxed) * .01f;
        if (!(mix > 0.f)) continue;
        if (!receivesSource(receivesSource, node)) continue;
        AlignTuneSnapshot snapshot;
        snapshot.mix = mix;
        for (size_t p = 0; p < creativeParameterCount; ++p)
            if (creativeParameters[p].kind == CreativeKind::tune)
                snapshot.settings.values[p] = values[creativeParameterIndex(size_t(slot), p)]->load(std::memory_order_relaxed);
        return snapshot;
    }
    return {};
}

Processor::ProcessingRequirements Processor::processingRequirements(const Graph& graph) const {
    ProcessingRequirements result;
    result.rackLatency = RoutingExecutor::graphLatency(graph, processingSampleRate);
    bool leadConnected = false, sidechainVoiceConnected = false;
    std::array<unsigned, RoutingExecutor::maxNodes> visited{};
    const auto visit = [&](auto&& walk, size_t index, bool mainWet) -> void {
        const unsigned flag = mainWet ? 2u : 1u;
        if (visited[index] & flag) return;
        visited[index] |= flag;
        const auto& node = graph.nodes[index];
        if (node.type == NodeType::lead) leadConnected = true;
        if (node.type == NodeType::voice) {
            const auto bit = uint8_t(1u << node.voiceSlot);
            result.connectedVoices |= bit;
            if (!mainWet) result.independentVoices |= bit;
        }
        const auto declaredLatency = routingDeclaredLatency(node.type);
        if (declaredLatency && node.enabled && node.type != NodeType::crossover) {
            const int slot = routingFxSlot(node.id);
            if (slot > 0) result.latencyEffects |= uint16_t(1u << slot);
        }
        if (node.enabled && !node.wetOwner && routingSupportsWetPocket(node.type)) {
            const auto wetOut = std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const auto& child) {
                return child.wetOwner == node.id && child.type == NodeType::wetOutput;
            });
            const auto resultNode = wetOut != graph.nodes.end() ? wetOut
                : std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const auto& child) {
                    return child.wetOwner == node.id; // Legacy single unpatched insert.
                });
            if (resultNode != graph.nodes.end()) walk(walk, size_t(resultNode - graph.nodes.begin()), mainWet);
        }
        for (const auto& link : graph.links) {
            if (link.destination != node.id) continue;
            if (!routingUsesInput(node, link.inputPin)) continue;
            const auto source = std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const auto& n) { return n.id == link.source; });
            if (source == graph.nodes.end()) continue;
            if (node.type == NodeType::sidechainBlend && node.enabled && link.inputPin == 1
                && source->type == NodeType::sidechain)
                sidechainVoiceConnected = true;
            walk(walk, size_t(source - graph.nodes.begin()), mainWet || (node.type == NodeType::mix && node.mainControls && link.inputPin == 1));
        }
    };
    for (size_t index = 0; index < graph.nodes.size(); ++index)
        if (graph.nodes[index].type == NodeType::output) visit(visit, index, false);

    const auto raw = [&](size_t i) { return values[i]->load(std::memory_order_relaxed); };
    const auto localSpectral = [&](size_t base) {
        return raw(base + 4) != 0 || raw(base + 5) != 0 || raw(base + 8) != 0
            || (raw(2) > 0 && raw(base + 6) > 0 && raw(base + 7) > 0);
    };
    if (leadConnected && raw(leadParameterStart) >= .5f)
        result.vocalLatency = raw(7) >= .5f || localSpectral(leadParameterStart);
    if (sidechainVoiceConnected && raw(sidechainParameterStart) >= .5f && raw(sidechainBlendParameterIndex) > 0)
        result.vocalLatency |= localSpectral(sidechainParameterStart);
    const bool doubleOn = raw(6) >= .5f;
    const bool advanced = raw(10) >= .5f;
    for (size_t slot = 0; slot < 8 && !result.vocalLatency; ++slot) {
        if (!(result.connectedVoices & (1u << slot))) continue;
        if (isVoiceReal(slot)) {
            const auto real = realVoiceParameterIndex(slot, 0);
            result.vocalLatency = raw(real) >= .5f &&
                ((raw(7) >= .5f && raw(4) != 0.f) || localSpectral(real));
        } else if (doubleOn) {
            result.vocalLatency = advanced ? raw(86 + slot) >= .5f && raw(voiceParameterIndex(slot, 0)) >= .5f : slot < 2;
        }
    }
    return result;
}

bool Processor::latencyDiffers(const ProcessingRequirements& request) const noexcept {
    return request.rackLatency != activeRequirements.rackLatency || request.vocalLatency != activeRequirements.vocalLatency;
}

RoutingValidation Processor::applyProcessingGraph(const Graph& graph, const ProcessingRequirements& requirements) {
    const auto result = engine.requestGraph(graph, requirements.connectedVoices, requirements.independentVoices);
    if (result) {
        activeRequirements = requirements;
        activeLatencyReadout.nodes = {};
        activeLatencyReadout.count = graph.nodes.size();
        for (size_t i = 0; i < graph.nodes.size(); ++i) {
            const auto& node = graph.nodes[i];
            // Source taps share the vocal alignment stage. FX report their own
            // prepared latency, not upstream, parallel or wet-pocket padding.
            const auto source = node.type == NodeType::lead || node.type == NodeType::voice
                || node.type == NodeType::sidechain;
            const int samples = source ? engine.vocalLatency()
                : node.enabled || node.type == NodeType::crossover || node.type == NodeType::harmonics ? routingDeclaredLatency(node, processingSampleRate) : 0;
            activeLatencyReadout.nodes[i] = {node.id, node.type, samples};
        }
        std::array<NodeType, 16> types{};
        for (const auto& node : graph.nodes)
            if (const int slot = routingFxSlot(node.id); slot > 0) types[size_t(slot)] = node.type;
        for (size_t slot = 1; slot < types.size(); ++slot) filterMotionTypes[slot].store(types[slot], std::memory_order_relaxed);
    }
    return result;
}

Graph Processor::qualitySnapshot(Graph graph) const {
    // Graph views/state show requested host/base quality, never a live modulated
    // value. Keep Raw's dormant quality visible and persistent as well.
    for (auto& node : graph.nodes) {
        if (node.type == NodeType::stereo) {
            const int slot = routingFxSlot(node.id);
            if (slot > 0) node.monoAudition = values[stereoMonoParameterStart + size_t(slot - 1)]->load(std::memory_order_relaxed) >= .5f;
        }
        if (node.type == NodeType::sidechainBlend)
            node.mix = values[sidechainBlendParameterIndex]->load(std::memory_order_relaxed) * .01f;
        if (node.type == NodeType::mix && !node.mainControls && node.id >= 200 && node.id < 248)
            node.mix = values[localMixParameterStart + node.id - 200]->load(std::memory_order_relaxed) * .01f;
        if (node.type == NodeType::spectralMorph) {
            const int spectralSlot = routingFxSlot(node.id);
            if (spectralSlot > 0) {
                std::array<float, spectralMorphParameterCount> v{};
                for (size_t p = 0; p < v.size(); ++p) v[p] = values[spectralMorphParameterIndex(size_t(spectralSlot), p)]->load(std::memory_order_relaxed);
                node.spectralMorph = spectralMorphFromValues(v);
            }
        }
        if (node.type == NodeType::harmonics) {
            const int slot = routingFxSlot(node.id);
            if (slot > 0) {
                const auto base = 94 + size_t(slot - 1) * 3;
                node.enabled = values[base]->load(std::memory_order_relaxed) >= .5f;
                node.mix = values[base + 1]->load(std::memory_order_relaxed) * .01f;
                for (size_t field = 0; field < harmonicsParameterCount; ++field)
                    node.harmonics.values[field] = values[harmonicsParameterIndex(size_t(slot), field)]->load(std::memory_order_relaxed);
            }
        }
        if (node.type == NodeType::autoLevel) {
            const int slot = routingFxSlot(node.id);
            if (slot > 0) {
                const auto base = 94 + size_t(slot - 1) * 3;
                node.enabled = values[base]->load(std::memory_order_relaxed) >= .5f;
                node.mix = values[base + 1]->load(std::memory_order_relaxed) * .01f;
                node.motion = values[base + 2]->load(std::memory_order_relaxed) * .01f;
                for (size_t p = legacyUtilityParameterCount; p < utilityParameterCount; ++p)
                    node.utility.values[p] = values[utilityParameterIndex(size_t(slot), p)]->load(std::memory_order_relaxed);
            }
        }
        if (node.type == NodeType::crossover) {
            const int slot = routingFxSlot(node.id);
            if (slot > 0) {
                node.crossoverSlope = int(values[crossoverSlopeParameterStart + size_t(slot - 1)]->load(std::memory_order_relaxed));
                node.bandCount = values[toneParameterIndex(size_t(slot), 6)]->load(std::memory_order_relaxed) >= 2.5f ? 3 : 2;
            }
        }
        if (node.type != NodeType::waveshaper) continue;
        const int slot = processorRouting::fxSlot(node.id);
        if (slot > 0 && slot < 16) {
            node.waveshaper.quality = std::clamp(int(values[waveQualityParameterStart + size_t(slot - 1)]->load(
                std::memory_order_relaxed)), 0, 2);
            node.waveshaper.levelMatch = values[waveLevelMatchParameterStart + size_t(slot - 1)]->load(std::memory_order_relaxed) >= 0.5f;
        }
    }
    return graph;
}

Graph Processor::getRoutingGraph() const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    return qualitySnapshot(routingDraft);
}

Processor::LatencyReadout Processor::getLatencyReadout() const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    auto readout = activeLatencyReadout;
    readout.pluginSamples = getLatencySamples();
    readout.sampleRate = processingSampleRate;
    readout.pending = restartPending;
    readout.showNodeReadouts = bool(routingLayout.getProperty(showNodeLatencyOption, true));
    readout.showPluginReadout = bool(routingLayout.getProperty(showPluginLatencyOption, true));
    return readout;
}

bool Processor::multibandLinearPhase(size_t slot, bool active) const {
    if (!crossoverSlopeParameterId(slot)) return false;
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    const auto& graph = active && prepared ? routingActive : routingDraft;
    const auto node = std::find_if(graph.nodes.begin(), graph.nodes.end(), [slot](const auto& n) {
        return n.type == NodeType::crossover && routingFxSlot(n.id) == int(slot);
    });
    return node != graph.nodes.end() && node->crossoverLinearPhase;
}

bool Processor::setMultibandLinearPhase(size_t slot, bool enabled, juce::String& error) {
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        auto graph = routingDraft;
        const auto node = std::find_if(graph.nodes.begin(), graph.nodes.end(), [slot](const auto& n) {
            return n.type == NodeType::crossover && routingFxSlot(n.id) == int(slot);
        });
        if (!crossoverSlopeParameterId(slot) || node == graph.nodes.end()) {
            error = "This Multiband node is no longer in the patch.";
            return false;
        }
        error.clear();
        if (node->crossoverLinearPhase == enabled) return true;
        const bool wasPending = restartPending;
        node->crossoverLinearPhase = enabled;
        if (!setRoutingGraphLocked(graph, error)) return false;
        requestActivation = restartPending || wasPending;
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true).withLatencyChanged(requestActivation));
    return true;
}

bool Processor::harmonicsMatch(size_t slot, bool active) const {
    if (!harmonicsParameterId(slot, 0).isNotEmpty()) return false;
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    const auto& graph = active && prepared ? routingActive : routingDraft;
    const auto node = std::find_if(graph.nodes.begin(), graph.nodes.end(), [slot](const auto& n) {
        return n.type == NodeType::harmonics && routingFxSlot(n.id) == int(slot);
    });
    return node != graph.nodes.end() && node->harmonicsMatch;
}

bool Processor::setHarmonicsMatch(size_t slot, bool enabled, juce::String& error) {
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        auto graph = routingDraft;
        const auto node = std::find_if(graph.nodes.begin(), graph.nodes.end(), [slot](const auto& n) {
            return n.type == NodeType::harmonics && routingFxSlot(n.id) == int(slot);
        });
        if (!harmonicsParameterId(slot, 0).isNotEmpty() || node == graph.nodes.end()) {
            error = "This Harmonics node is no longer in the patch.";
            return false;
        }
        error.clear();
        if (node->harmonicsMatch == enabled) return true;
        const bool wasPending = restartPending;
        node->harmonicsMatch = enabled;
        if (!setRoutingGraphLocked(graph, error)) return false;
        requestActivation = restartPending || wasPending;
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true).withLatencyChanged(requestActivation));
    return true;
}

juce::String Processor::getRoutingError() const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    return routingError;
}

bool Processor::routingRestartPending() const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    return restartPending;
}

unsigned Processor::spentFxSlots() const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    unsigned spent = 0;
    for (const auto& node : routingDraft.nodes)
        if (const int slot = processorRouting::fxSlot(node.id); slot > 0 && processorRouting::isEffect(node.type)) spent |= 1u << slot;
    // A pending deletion still owns its parameter bank in the running graph.
    for (const auto& node : routingActive.nodes)
        if (const int slot = processorRouting::fxSlot(node.id); slot > 0 && processorRouting::isEffect(node.type)) spent |= 1u << slot;
    return spent;
}

bool Processor::setRoutingGraphLocked(const Graph& graph, juce::String& error, bool restoreHistory) {
    // Accepted latency-changing edits are explicit drafts, never audio plans.
    // Rejected edits leave both the running graph and draft untouched.
    Graph boundedGraph = graph;
    for (auto& node : boundedGraph.nodes) boundProcessorTone(node);
    const auto sourceValidation = processorRouting::validate(boundedGraph);
    if (!sourceValidation) {
        error = routingError = juce::String(sourceValidation.message);
        return false;
    }
    Graph candidate = removeLegacySumNodes(boundedGraph);
    const auto validation = processorRouting::validate(candidate);
    if (!validation) {
        error = routingError = juce::String(validation.message);
        return false;
    }
    auto proposedOwners = fxSlotOwners;
    const auto unavailable = spentFxSlots();
    for (const auto& node : candidate.nodes) {
        const int slot = processorRouting::fxSlot(node.id);
        // Slot zero is the dedicated, restorable legacy Chorale singleton, not
        // a disposable slot. Graph validation forbids other FX at that ID.
        if (slot <= 0 || !processorRouting::isEffect(node.type)) continue;
        auto& owner = proposedOwners[size_t(slot)];
        const bool survives = std::any_of(routingDraft.nodes.begin(), routingDraft.nodes.end(),
            [&](const RoutingNode& prior) { return prior.id == node.id && prior.type == node.type; });
        if (owner.identity.isNotEmpty() && owner.type == node.type && (survives || restoreHistory)) continue;
        if (unavailable & (1u << slot)) {
            error = routingError = "FX slot " + juce::String(slot)
                + " is still occupied by the current or running graph.";
            return false;
        }
        owner = {juce::Uuid().toString(), node.type};
    }
    const auto runtimeGraph = processingGraph(candidate, &routingDraft);
    const auto requirements = processingRequirements(runtimeGraph);
    const bool defer = prepared && latencyDiffers(requirements);
    if (defer) {
        // Host parameters share effect slots. A pending replacement must not
        // initialize controls belonging to a different, still-running machine.
        for (const auto& old : routingActive.nodes) {
            if (!processorRouting::isEffect(old.type)) continue;
            const auto replacement = std::find_if(candidate.nodes.begin(), candidate.nodes.end(),
                [&](const RoutingNode& n) { return n.id == old.id; });
            if (replacement != candidate.nodes.end() && replacement->type != old.type) {
                error = routingError = "Deactivate the plugin before replacing an occupied FX slot in a latency-changing graph";
                return false;
            }
        }
    }
    if (prepared && !defer) {
        const auto requested = applyProcessingGraph(runtimeGraph, requirements);
        if (!requested) {
            error = routingError = juce::String(requested.message);
            return false;
        }
    }
    // Retire assignments when an FX machine disappears or changes type; stable
    // host slot IDs must never make a replacement inherit another machine's map.
    auto retainedModulation = modulationState;
    for (const auto& old : routingActive.nodes) {
        if (defer) break; // Do not remove modulation from the still-running graph.
        if (!processorRouting::isEffect(old.type) && old.type != NodeType::mix) continue;
        const auto same = std::find_if(candidate.nodes.begin(), candidate.nodes.end(),
            [&](const RoutingNode& n) { return n.id == old.id && n.type == old.type; });
        if (same != candidate.nodes.end()) continue;
        if (old.type == NodeType::mix) {
            const auto id = old.mainControls ? juce::String("double") : localMixParameterId(old.id);
            auto& assignments = retainedModulation.assignments;
            assignments.erase(std::remove_if(assignments.begin(), assignments.end(), [&](const Assignment& a) {
                return a.targetParameterId == id;
            }), assignments.end());
            continue;
        }
        const int slot = processorRouting::fxSlot(old.id);
        const auto prefix = slot == 0 ? juce::String("chorale") : "fx" + juce::String(slot);
        auto& assignments = retainedModulation.assignments;
        assignments.erase(std::remove_if(assignments.begin(), assignments.end(), [&](const Assignment& a) {
            if (!a.targetParameterId.startsWith(prefix)) return false;
            if (slot == 0) return true;
            const auto suffix = a.targetParameterId.substring(prefix.length());
            return !suffix.isEmpty() && !juce::CharacterFunctions::isDigit(suffix[0]);
        }), assignments.end());
    }
    if (retainedModulation.assignments.size() != modulationState.assignments.size()) {
        juce::String ignored;
        setModulationState(retainedModulation, ignored);
    }
    for (size_t slot = 1; slot < proposedOwners.size(); ++slot)
        if (!proposedOwners[slot].identity.isEmpty() && proposedOwners[slot].identity != fxSlotOwners[slot].identity)
            writeFilterMotion(slot, {});
    fxSlotOwners = std::move(proposedOwners);
    routingDraft = candidate;
    restartPending = defer;
    if (!defer) routingActive = std::move(candidate);
    routingError.clear();
    error.clear();
    return true;
}

bool Processor::setRoutingGraph(const Graph& graph, juce::String& error) {
    return setRoutingGraphImpl(graph, error, nullptr);
}

bool Processor::ensureSidechainBlend(juce::String& error) {
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        error.clear();
        if (std::any_of(routingDraft.nodes.begin(), routingDraft.nodes.end(), [](const auto& node) {
                return node.type == NodeType::sidechainBlend;
            })) return true;
        auto graph = routingDraft;
        const auto insertion = processorRouting::insertSidechainBlend(graph);
        if (!insertion) {
            error = juce::String(insertion.message);
            return false;
        }
        if (!setRoutingGraphLocked(graph, error)) return false;
        requestActivation = restartPending;
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true).withLatencyChanged(requestActivation));
    return true;
}

bool Processor::setRoutingGraphImpl(const Graph& graph, juce::String& error, const uint64_t* historyRevision) {
    bool accepted;
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        if (historyRevision && *historyRevision != routingStateRevision) {
            error = "The patch has been reloaded; its previous Routing history cannot be applied.";
            return false;
        }
        const auto previousOwners = fxSlotOwners;
        const auto previous = qualitySnapshot(routingDraft);
        accepted = setRoutingGraphLocked(graph, error, historyRevision != nullptr);
        requestActivation = accepted && restartPending;
        if (accepted) {
            // Only intentional inspector edits/new nodes update automation.
            // A cable-only edit must not overwrite host-automated FX values.
            for (const auto& node : routingDraft.nodes) {
                if (node.type == NodeType::mix && !node.mainControls && node.id >= 200 && node.id < 248) {
                    const auto oldMix = std::find_if(previous.nodes.begin(), previous.nodes.end(), [&](const RoutingNode& n) {
                        return n.id == node.id && n.type == NodeType::mix && !n.mainControls;
                    });
                    if (oldMix == previous.nodes.end() || oldMix->mix != node.mix)
                        setParameterValue(parameterIds[localMixParameterStart + node.id - 200], node.mix * 100);
                }
                if (!processorRouting::isEffect(node.type)) continue;
                const auto old = std::find_if(previous.nodes.begin(), previous.nodes.end(),
                    [&](const RoutingNode& n) { return n.id == node.id && n.type == node.type; });
                const auto slot = size_t(processorRouting::fxSlot(node.id));
                if (slot > 0 && fxSlotOwners[slot].identity != previousOwners[slot].identity) {
                    fxMatches[slot].send(volume_match::clear);
                    setParameterValue(fxVolumeMatchParameterId(slot), 0.f);
                }
                // Restoring the reserved Chorale does not initialize a new
                // identity. Leave its dormant host parameter values intact.
                if (slot == 0 && old == previous.nodes.end()) continue;
                if (old == previous.nodes.end() || old->enabled != node.enabled)
                    setParameterValue(fxParameterId(slot, size_t(0)), node.enabled ? 1.0f : 0.0f);
                if (old == previous.nodes.end() || old->mix != node.mix)
                    setParameterValue(fxParameterId(slot, size_t(1)), node.mix * 100);
                if (old == previous.nodes.end() || old->motion != node.motion)
                    setParameterValue(fxParameterId(slot, size_t(2)), node.motion * 100);
                if (slot > 0 && node.type == NodeType::spectralMorph) {
                    const auto next = spectralMorphValues(node.spectralMorph);
                    const auto before = old == previous.nodes.end() ? next : spectralMorphValues(old->spectralMorph);
                    for (size_t p = 0; p < next.size(); ++p)
                        if (old == previous.nodes.end() || next[p] != before[p])
                            setParameterValue(parameterIds[spectralMorphParameterIndex(slot, p)], next[p]);
                }
                if (slot > 0 && isCreativeEffect(node.type)) {
                    for (size_t p = 0; p < creativeParameterCount; ++p)
                        if (old == previous.nodes.end() || node.creative.values[p] != old->creative.values[p])
                            setParameterValue(parameterIds[creativeParameterIndex(slot, p)], node.creative.values[p]);
                }
                if (slot > 0 && node.type == NodeType::stereo && (old == previous.nodes.end() || node.monoAudition != old->monoAudition))
                    setParameterValue(parameterIds[stereoMonoParameterStart + slot - 1], node.monoAudition ? 1.f : 0.f);
                if (slot > 0 && isUtilityEffect(node.type)) {
                    const auto first = node.type == NodeType::autoLevel ? legacyUtilityParameterCount : 0;
                    const auto end = node.type == NodeType::autoLevel ? utilityParameterCount : legacyUtilityParameterCount;
                    for (size_t p = first; p < end; ++p)
                        if (old == previous.nodes.end() || node.utility.values[p] != old->utility.values[p])
                            setParameterValue(parameterIds[utilityParameterIndex(slot, p)], node.utility.values[p]);
                }
                if (slot > 0 && node.type == NodeType::crossover && old == previous.nodes.end())
                    setParameterValue(crossoverSlopeParameterId(slot), float(node.crossoverSlope));
                if (slot > 0 && node.type == NodeType::spatialEq) {
                    for (size_t band = 0; band < node.spatialEq.bands.size(); ++band) {
                        const auto next = processorRouting::spatialEqBandValues(node.spatialEq.bands[band]);
                        const auto before = old == previous.nodes.end() ? next : processorRouting::spatialEqBandValues(old->spatialEq.bands[band]);
                        for (size_t p = 0; p < next.size(); ++p)
                            if (old == previous.nodes.end() || next[p] != before[p])
                                setParameterValue(parameterIds[spatialEqParameterIndex(slot, band, p)], next[p]);
                        const auto slope = processorRouting::spatialEqSlopeIndex(float(node.spatialEq.bands[band].slopeDbPerOctave));
                        if (old == previous.nodes.end()
                            || slope != processorRouting::spatialEqSlopeIndex(float(old->spatialEq.bands[band].slopeDbPerOctave)))
                            setParameterValue(parameterIds[spatialEqSlopeParameterIndex(slot, band)], float(slope));
                        const auto dynamics = processorRouting::spatialEqDynamicValues(node.spatialEq.bands[band]);
                        const auto beforeDynamics = old == previous.nodes.end() ? dynamics
                            : processorRouting::spatialEqDynamicValues(old->spatialEq.bands[band]);
                        for (size_t p = 0; p < dynamics.size(); ++p)
                            if (old == previous.nodes.end() || dynamics[p] != beforeDynamics[p])
                                setParameterValue(parameterIds[spatialEqDynamicParameterIndex(slot, band, p)], dynamics[p]);
                    }
                }
                if (slot > 0 && node.type == NodeType::harmonics) {
                    for (size_t field = 0; field < harmonicsParameterCount; ++field)
                        if (old == previous.nodes.end() || old->type != node.type || node.harmonics.values[field] != old->harmonics.values[field])
                            setParameterValue(parameterIds[harmonicsParameterIndex(slot, field)], harmonicsBound(field, node.harmonics.values[field]));
                }
                if (slot > 0 && node.type != NodeType::chorale && node.type != NodeType::spectralMorph
                    && node.type != NodeType::spatialEq && node.type != NodeType::harmonics && !isCreativeEffect(node.type) && !isUtilityEffect(node.type)) {
                    const auto next = processorToneValues(node);
                    const auto before = old == previous.nodes.end() ? next : processorToneValues(*old);
                    if (node.type == NodeType::waveshaper && (old == previous.nodes.end() || node.waveshaper.shape != old->waveshaper.shape))
                        setParameterValue(parameterIds[waveAlgorithmParameterStart + slot - 1], float(node.waveshaper.shape + 1));
                    if (old == previous.nodes.end() || node.waveshaper.raw != old->waveshaper.raw)
                        setParameterValue(parameterIds[waveExtraParameterStart + (slot - 1) * 2], node.waveshaper.raw ? 1 : 0);
                    if (old == previous.nodes.end() || node.waveshaper.shapeAmount != old->waveshaper.shapeAmount)
                        setParameterValue(parameterIds[waveExtraParameterStart + (slot - 1) * 2 + 1], node.waveshaper.shapeAmount * 100);
                    if (old == previous.nodes.end() || node.waveshaper.quality != old->waveshaper.quality)
                        setParameterValue(parameterIds[waveQualityParameterStart + slot - 1], float(node.waveshaper.quality));
                    if (old == previous.nodes.end() || node.waveshaper.levelMatch != old->waveshaper.levelMatch)
                        setParameterValue(parameterIds[waveLevelMatchParameterStart + slot - 1], node.waveshaper.levelMatch ? 1 : 0);
                    for (size_t f = 0; f < next.size(); ++f)
                        if (old == previous.nodes.end() || next[f] != before[f])
                            setParameterValue(parameterIds[toneParameterIndex(slot, f)], next[f]);
                }
            }
        }
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true).withLatencyChanged(requestActivation));
    return accepted;
}

juce::ValueTree Processor::getRoutingLayout() const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    return routingLayout.createCopy();
}

void Processor::setRoutingLayout(const juce::ValueTree& layout) {
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        // Keep a fixed wrapper so arbitrary UI layout state cannot collide with
        // the graph or APVTS state. Never retain a mutable caller-owned tree.
        if (layout.hasType("RoutingLayout")) routingLayout = layout.createCopy();
        else {
            routingLayout = juce::ValueTree("RoutingLayout");
            if (layout.isValid()) routingLayout.addChild(layout.createCopy(), -1, nullptr);
        }
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
}

void Processor::disconnectVoiceLocked(size_t slot) {
    auto& links = routingDraft.links;
    links.erase(std::remove_if(links.begin(), links.end(), [&](const RoutingLink& link) {
        return std::any_of(routingDraft.nodes.begin(), routingDraft.nodes.end(), [&](const RoutingNode& node) {
            return node.type == NodeType::voice && node.voiceSlot == int(slot) && node.id == link.source;
        });
    }), links.end());
}

void Processor::reconnectVoice(Graph& graph, size_t slot, bool directFallback) {
    auto source = std::find_if(graph.nodes.begin(), graph.nodes.end(), [&](const RoutingNode& node) {
        return node.type == NodeType::voice && node.voiceSlot == int(slot);
    });
    if (source == graph.nodes.end()) {
        if (graph.nodes.size() >= RoutingExecutor::maxNodes) return;
        std::uint32_t id = std::uint32_t(slot + 2);
        const auto occupied = [&](std::uint32_t candidate) {
            return std::any_of(graph.nodes.begin(), graph.nodes.end(),
                [&](const RoutingNode& node) { return node.id == candidate; });
        };
        if (occupied(id)) {
            id = 200;
            while (occupied(id)) ++id;
        }
        graph.nodes.push_back({id, NodeType::voice, int(slot)});
        source = std::prev(graph.nodes.end());
    }
    const auto sourceId = source->id;
    if (std::any_of(graph.links.begin(), graph.links.end(),
        [&](const RoutingLink& link) { return link.source == sourceId; })) return;
    // New voices join the main wet input directly; compensation is automatic.
    // Do not invent a destination when a custom graph omits the main Mix.
    for (const auto& mix : graph.nodes) {
        if (mix.type != NodeType::mix || !mix.mainControls) continue;
        if (graph.links.size() < RoutingExecutor::maxLinks)
            graph.links.push_back({sourceId, mix.id, 1});
        return;
    }
    if (directFallback && graph.links.size() < RoutingExecutor::maxLinks &&
        std::any_of(graph.nodes.begin(), graph.nodes.end(), [](const auto& node) {
            return node.id == 13 && node.type == NodeType::output;
        }))
        graph.links.push_back({sourceId, 13, 0});
}

bool Processor::addVoice() {
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        size_t slot = 0;
        while (slot < 8 && values[86 + slot]->load(std::memory_order_relaxed) >= 0.5f) ++slot;
        if (slot == 8) return false;
        reconnectVoice(routingDraft, slot);
        setParameterValue(voiceParameterId(slot, size_t(0)), 1);
        setParameterValue(voicePresentParameterId(slot), 1);
        juce::String error;
        setRoutingGraphLocked(routingDraft, error);
        advancedInitialized.store(true, std::memory_order_relaxed);
        requestActivation = restartPending;
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true).withLatencyChanged(requestActivation));
    return true;
}

void Processor::removeVoice(size_t slot) {
    if (slot >= 8) return;
    bool requestActivation = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(controlMutex);
        setParameterValue(voicePresentParameterId(slot), 0);
        setParameterValue(voiceRealParameterId(slot, 0), 0);
        setParameterValue(voiceRealModeParameterId(slot), 0);
        auto state = modulationState;
        const auto prefix = "voice" + juce::String(int(slot + 1));
        state.assignments.erase(std::remove_if(state.assignments.begin(), state.assignments.end(),
            [&](const Assignment& a) { return a.targetParameterId.startsWith(prefix); }), state.assignments.end());
        juce::String modulationError;
        setModulationState(state, modulationError);
        disconnectVoiceLocked(slot);
        juce::String error;
        setRoutingGraphLocked(routingDraft, error);
        advancedInitialized.store(true, std::memory_order_relaxed);
        requestActivation = restartPending;
    }
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true).withLatencyChanged(requestActivation));
}

std::array<VoiceSnapshot, 8> Processor::getVoiceSnapshots() const {
    return voiceBridge.snapshot();
}

VoiceSnapshot Processor::getLeadSnapshot() const {
    return voiceBridge.leadSnapshot();
}

ModulationState Processor::getModulationState() const {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    return modulationState;
}

bool Processor::setModulationState(const ModulationState& state, juce::String& error) {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    error.clear();
    const auto fail = [&](const char* text) { error = text; return false; };
    if (state.modulators.size() > ModulationBackend::maxModulators
        || state.assignments.size() > ModulationBackend::maxAssignments)
        return fail("Modulation capacity exceeded (16 modulators / 256 assignments)");
    ModulationBackend::Plan plan;
    for (const auto& m : state.modulators) {
        if (!m.id || !std::isfinite(m.rateHz) || m.rateHz < 0.001f || m.rateHz > 100
            || !std::isfinite(m.division) || m.division < 0.015625f || m.division > 256
            || !std::isfinite(m.phase) || m.phase < 0 || m.phase >= 1
            || !std::isfinite(m.depth) || m.depth < 0 || m.depth > 1
            || !std::isfinite(m.shape) || m.shape < 0 || m.shape > 1
            || !std::isfinite(m.smoothing) || m.smoothing < 0 || m.smoothing > 1
            || int(m.type) < 0 || int(m.type) > 1 || int(m.waveform) < 0 || int(m.waveform) > 3
            || int(m.retrigger) < 0 || int(m.retrigger) > 2)
            return fail("Invalid modulator controls or identity");
        for (size_t i = 0; i < plan.modulatorCount; ++i)
            if (plan.modulators[i].id == m.id) return fail("Duplicate modulator ID");
        plan.modulators[plan.modulatorCount++] = m;
    }
    for (size_t aIndex = 0; aIndex < state.assignments.size(); ++aIndex) {
        const auto& a = state.assignments[aIndex];
        size_t source = plan.modulatorCount, target = parameterIds.size();
        for (size_t i = 0; i < plan.modulatorCount; ++i) if (plan.modulators[i].id == a.modulatorId) source = i;
        for (size_t i = 0; i < parameterIds.size(); ++i) if (a.targetParameterId == parameterIds[i]) target = i;
        if (source == plan.modulatorCount || target == parameterIds.size()) return fail("Unknown modulation source or parameter ID");
        if (target >= harmonicsParameterStart) return fail("Harmonics controls are host automation only, not modulation targets");
        if (target >= realVoiceParameterStart) {
            const auto field = (target - realVoiceParameterStart) % realVoiceParameterStride;
            if (field == 0 || field == 9) return fail("Real voice On and Source are host automation only");
        } else if (target >= tuneParameterStart) {
            if (creativeParameters[preTuneCreativeParameterCount + (target - tuneParameterStart) % tuneParameterCount].discrete)
                return fail("Discrete Tune controls are host automation only");
        } else if (target >= crossoverSlopeParameterStart) return fail("Multiband transition width is host automation only, not a modulation target");
        else if (target >= fxVolumeMatchParameterStart) return fail("Match switches are host automation only, not modulation targets");
        else if (target >= spatialEqParameterStart) return fail("3D EQ controls are host automation only, not modulation targets");
        else if (target >= sidechainBlendParameterIndex) return fail("Sidechain controls are host automation only, not modulation targets");
        else if (target >= vocalGlitchParameterStart) return fail("Vocal Glitch controls are host automation only, not modulation targets");
        else if (target >= stereoMonoParameterStart) return fail("Mono Audition is host automation only, not a continuous modulation target");
        else if (target >= spectralMorphParameterStart) {
            const auto field = (target - spectralMorphParameterStart) % spectralMorphParameterCount;
            if (spectralMorphParameters[field].discrete) return fail("Spectral Mode, FFT and Freeze are host automation only, not continuous modulation targets");
        }
        if (target == 8 || target == 10 || (target >= 86 && target < 94))
            return fail("Bypass and structural controls cannot be modulation targets");
        if (!std::isfinite(a.depth) || std::abs(a.depth) > 1) return fail("Assignment depth must be -1..1");
        for (size_t previous = 0; previous < aIndex; ++previous)
            if (state.assignments[previous].modulatorId == a.modulatorId
                && state.assignments[previous].targetParameterId == a.targetParameterId)
                return fail("Duplicate modulation assignment");
        if (a.enabled) plan.assignments[plan.assignmentCount++] = {
            uint16_t(source), uint16_t(target), a.depth};
    }
    if (!modulation.publish(plan)) return fail("Modulation publication busy; retry the edit");
    modulationState = state;
    const auto assigning = assignmentId.load();
    if (assigning && std::none_of(state.modulators.begin(), state.modulators.end(),
        [=](const Modulator& m) { return m.id == assigning; })) assignmentId.store(0);
    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true));
    return true;
}

void Processor::beginModulationAssignment(uint32_t id) {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    for (const auto& m : modulationState.modulators)
        if (m.id == id) { assignmentId.store(id); return; }
    assignmentId.store(0);
}
void Processor::endModulationAssignment() { assignmentId.store(0); }
uint32_t Processor::modulationAssignmentId() const noexcept { return assignmentId.load(); }
bool Processor::setModulationDepth(uint32_t id, const juce::String& parameterId, float depth) {
    const std::lock_guard<std::recursive_mutex> lock(controlMutex);
    auto state = modulationState;
    auto found = std::find_if(state.assignments.begin(), state.assignments.end(),
        [&](const Assignment& a) { return a.modulatorId == id && a.targetParameterId == parameterId; });
    if (found != state.assignments.end()) found->depth = depth;
    else state.assignments.push_back({id, parameterId, depth, true});
    juce::String error;
    return setModulationState(state, error);
}

void Processor::updateModulationValues() {
    modulationSnapshotSequence.fetch_add(1);
    modulation.tick(modulationContributions);
    const auto targets = modulation.targets();
    if (!targets.empty())
        for (size_t i = 0; i < values.size(); ++i)
            effectiveValues[i] = values[i]->load(std::memory_order_relaxed);
    std::array<bool, parameterIds.size()> nextTargetMask{};
    for (const size_t i : targets) {
        nextTargetMask[i] = true;
        const float raw = effectiveValues[i];
        auto* parameter = rangedParameters[i];
        const float base = parameter->convertTo0to1(raw);
        const float normalized = std::clamp(base + modulationContributions[i], 0.0f, 1.0f);
        float effective = parameter->convertFrom0to1(normalized);
        // Keep the Schmitt state even when summed contributions cross zero.
        // Dwell is measured in samples, not ticks: extra note ticks cannot
        // shorten the switching interval or make it depend on host block size.
        if (steppedParameters[i]) {
            const float previousRaw = activeTargetMask[i] ? snapshotEffective[i].load() : raw;
            const float previous = parameter->convertTo0to1(previousRaw);
            const float proposed = parameter->convertTo0to1(effective);
            const float step = 1.0f / float(std::max(1, parameter->getNumSteps() - 1));
            if (proposed != previous) {
                if (processedSamples < discreteHoldUntil[i] || std::abs(normalized - previous) < step * 0.6f)
                    effective = previousRaw;
                else discreteHoldUntil[i] = processedSamples + uint64_t(processingSampleRate * 0.020);
            }
        }
        effectiveValues[i] = effective;
        snapshotBase[i].store(raw);
        snapshotEffective[i].store(effective);
        snapshotTargeted[i].store(true);
    }
    for (size_t i = 0; i < values.size(); ++i)
        if (activeTargetMask[i] && !nextTargetMask[i]) {
            snapshotTargeted[i].store(false);
            discreteHoldUntil[i] = 0;
        }
    activeTargetMask = nextTargetMask;
    modulationSnapshotSequence.fetch_add(1);
}

ModulationSnapshot Processor::getModulationSnapshot() const {
    ModulationSnapshot result;
    result.targets.reserve(parameterIds.size());
    const auto isTarget = [](size_t i) {
        if (i >= harmonicsParameterStart) return false;
        if (i >= realVoiceParameterStart) {
            const auto field = (i - realVoiceParameterStart) % realVoiceParameterStride;
            return field != 0 && field != 9;
        }
        if (i >= tuneParameterStart)
            return !creativeParameters[preTuneCreativeParameterCount + (i - tuneParameterStart) % tuneParameterCount].discrete;
        if (i == 8 || i == 10 || (i >= 86 && i < 94) || i >= stereoMonoParameterStart) return false;
        return i < spectralMorphParameterStart
            || !spectralMorphParameters[(i - spectralMorphParameterStart) % spectralMorphParameterCount].discrete;
    };
    std::array<float, parameterIds.size()> baseRaw{}, effectiveRaw{};
    for (int attempt = 0; attempt < 4; ++attempt) {
        const auto before = modulationSnapshotSequence.load();
        if (before & 1) continue;
        bool sourcesConsistent = false;
        result.modulators = modulation.snapshots(&sourcesConsistent);
        result.targets.clear();
        if (!sourcesConsistent) continue;
        for (size_t i = 0; i < values.size(); ++i) {
            if (!isTarget(i)) continue;
            const bool assigned = snapshotTargeted[i].load();
            const float raw = assigned ? snapshotBase[i].load() : values[i]->load(std::memory_order_relaxed);
            baseRaw[i] = raw;
            effectiveRaw[i] = assigned ? snapshotEffective[i].load() : raw;
        }
        if (before != modulationSnapshotSequence.load()) continue;
        // Finish expensive normalization/String construction only after copying
        // a stable frame; a UI read need not fit those operations between ticks.
        for (size_t i = 0; i < values.size(); ++i) {
            if (!isTarget(i)) continue;
            const float base = rangedParameters[i]->convertTo0to1(baseRaw[i]);
            const float effective = rangedParameters[i]->convertTo0to1(effectiveRaw[i]);
            result.targets.push_back({parameterIds[i], base, effective, effective - base});
        }
        return result;
    }
    result.consistent = false;
    result.modulators.clear();
    result.targets.clear();
    return result;
}

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }

} // namespace vocalstack

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new vocalstack::Processor(); }
