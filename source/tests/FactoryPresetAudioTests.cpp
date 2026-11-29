// Processor integration test registered as eight per-preset CTest shards.
//
// stdout is CSV (48 rows); diagnostics/summary go to stderr. No user preferences.
// Optional single argument: factory index 0..7, for six-case bounded shards.
// With no arguments all 48 cases run. Two fresh processors per case verify reproducibility.
// Fixture: five seconds of voiced 173/1091 Hz decaying pulses every 370 ms,
// 3 ms-ish attack, fixed amplitude .2, NOT peak/RMS normalized. Analytic input
// bound .26 (-11.70 dBFS); right stereo channel uses .8 amplitude and .23-radian
// upper-partial offset. Mono uses left. This is synthetic, not recorded speech.
// .25 s silent preroll settles controls; 15 s silence follows excitation.
// Windows follow reported processor latency: active [latency, latency+5s),
// tail [latency+5s, latency+20s), final [latency+19s, latency+20s).
// RMS pools channel energy; peaks are sample peaks, NOT true peaks. All output
// samples (including preroll, latency and tails) are checked for finiteness.
// Gates: no sample clipping, non-silent active audio and tail, final-second
// energy below first tail second. No arbitrary equal-loudness/preset matching,
// automatic trim, LUFS, RT60, universal input headroom or listening claims.
// Old whole-preset output cannot be recovered by dividing by four: dry/wet
// blend is linear and only the reverb wet branch received the calibration.
//
// 2026-11-12 MSVC Release review, calibrated current library: 48 cases / 96
// renders passed. Measured input peak -12.880505..-12.880441 dBFS, pooled RMS
// -30.195836..-29.333972 dBFS. Worst output sample peaks across rates/layouts:
// Dark Lead -16.312783; Grit Adlibs -16.326572; Deep Double -19.931046;
// Night Echo -19.066225; Cloud Choir -24.478502; Clean Vocal Utility -18.180509;
// Vocal Filter Motion -24.089833; Shimmer Bloom -24.169750 dBFS.
// No output-trim adjustment evidenced by this modest-input fixture. Preserve
// the existing -3 dB trims / Shimmer Bloom -6 dB and intentional level/tail
// differences. These are observations, not brittle goldens or guarantees for
// arbitrary recordings. Full per-case CSV is generated on stdout; retain it
// in ignored build storage. No production source/preset changes were made.
#include "PresetManager.h"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <vector>

using namespace vocalstack;
namespace {
constexpr double pi = 3.14159265358979323846;
constexpr int maxBlock = 257;
constexpr std::array<int, 7> blocks{1, 17, 64, 137, 257, 31, 113};
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void success(const juce::Result& result) {
    if (result.failed()) throw std::runtime_error(result.getErrorMessage().toStdString());
}
struct TemporaryFolder {
    juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("VocalStackFactoryAudio-" + juce::Uuid().toString());
    TemporaryFolder() { success(root.createDirectory()); }
    ~TemporaryFolder() { root.deleteRecursively(); }
};
struct Meter {
    double energy = 0, peak = 0;
    uint64_t samples = 0, clipped = 0;
    void add(float sample) {
        require(std::isfinite(sample), "Nonfinite sample");
        const double x = sample;
        energy += x * x;
        peak = std::max(peak, std::abs(x));
        ++samples;
        if (std::abs(x) >= 1) ++clipped;
    }
    double rms() const { return std::sqrt(energy / double(std::max(uint64_t{1}, samples))); }
};
double db(double amplitude) { return 20 * std::log10(std::max(1.e-30, amplitude)); }
void validateAutoLevel(const juce::File& preferences) {
    constexpr size_t slot = 15;
    constexpr uint32_t nodeId = 114;
    constexpr double rate = 48000;
    using U = UtilityParameter;
    const auto id = [](U field) { return utilityParameterId(slot, size_t(field)); };
    const auto read = [](Processor& owner, const juce::String& param) {
        const auto* value = owner.parameters.getRawParameterValue(param);
        require(value != nullptr, "Missing Auto Level host parameter");
        return value->load();
    };
    const auto write = [](Processor& owner, const juce::String& param, float raw) {
        auto* value = owner.parameters.getParameter(param);
        require(value != nullptr, "Missing Auto Level host parameter");
        value->setValueNotifyingHost(value->convertTo0to1(raw));
    };
    const auto near = [](float actual, float expected, const char* message) {
        require(std::abs(actual - expected) < 1.e-4f * std::max(1.f, std::abs(expected)), message);
    };
    auto p = std::make_unique<Processor>();
    Graph g{{{1, NodeType::lead}, {nodeId, NodeType::autoLevel}, {13, NodeType::output}},
            {{1, nodeId, 0}, {nodeId, 13, 0}}};
    auto& node = g.nodes[1];
    node.enabled = true;
    node.mix = 1.f;
    const std::array<float, 10> controls{-16.f, 350.f, 120.f, .5f, 100.f, 4.f, 8.f, 1.f, -48.f, 1.f};
    for (size_t i = 0; i < controls.size(); ++i)
        node.utility.values[legacyUtilityParameterCount + i] = controls[i];
    juce::String error;
    const bool accepted = p->setRoutingGraph(g, error);
    require(accepted, error.toRawUTF8());
    for (size_t i = 0; i < controls.size(); ++i)
        near(read(*p, utilityParameterId(slot, legacyUtilityParameterCount + i)), controls[i], "Auto Level graph control did not seed host");

    PresetManager presets(*p, preferences);
    const auto trim = id(U::autoLevelOutputTrimDb);
    write(*p, trim, 2.f);
    const auto saved = presets.captureText("Auto Level regression");
    success(presets.load({PresetManager::factoryNames()[0], {}, 0}));
    success(presets.loadText(saved));
    const auto xml = juce::parseXML(p->settingsText());
    require(xml != nullptr, "Recalled state XML did not parse");
    const auto patch = juce::ValueTree::fromXml(*xml);
    Graph active;
    require(processorRouting::decode(patch.getChildWithName("ActiveRoutingGraph"), active), "Recalled Auto Level graph did not decode");
    const auto restored = std::find_if(active.nodes.begin(), active.nodes.end(), [](const RoutingNode& n) { return n.id == nodeId; });
    require(restored != active.nodes.end() && restored->type == NodeType::autoLevel
        && std::equal(g.links.begin(), g.links.end(), active.links.begin(), active.links.end(),
            [](const RoutingLink& a, const RoutingLink& b) {
                return a.source == b.source && a.destination == b.destination
                    && a.inputPin == b.inputPin && a.sourcePin == b.sourcePin;
            }), "Preset did not restore the active Auto Level route");
    for (size_t i = 0; i < controls.size(); ++i) {
        const auto field = legacyUtilityParameterCount + i;
        const auto expected = field == size_t(U::autoLevelOutputTrimDb) ? 2.f : controls[i];
        near(read(*p, utilityParameterId(slot, field)), expected, "Preset did not recall Auto Level host control");
        near(restored->utility.values[field], expected, "Preset did not recall Auto Level graph control");
    }
    near(read(*p, fxParameterId(slot, "On")), 1, "Preset did not recall Auto Level On");
    near(read(*p, fxParameterId(slot, "Mix")), 100, "Preset did not recall Auto Level Mix");

    p->prepareToPlay(rate, maxBlock);
    int latency = p->getLatencySamples();
    require(latency == 0, "Auto Level introduced latency on an otherwise unlatenced route");
    juce::MidiBuffer midi;
    int position = 0;
    const auto gain = [](double db) { return std::pow(10., db / 20.); };
    const auto tone = [](int sample, int channel) {
        return float(.08 * std::sin(2 * pi * (channel ? 337 : 223) * sample / rate));
    };
    juce::AudioBuffer<float> storage(2, maxBlock);
    const auto checkAudio = [&](double scale, const juce::String& message, bool hostBypass = false) {
        // Keep phase and detector history continuous through the host edits.
        const int measureFrom = position + latency + int(rate * 1.5);
        const int end = measureFrom + 4096;
        double maxError = 0;
        for (size_t block = 0; position < end; ++block) {
            const int samples = std::min(blocks[block % blocks.size()], end - position);
            juce::AudioBuffer<float> audio(storage.getArrayOfWritePointers(), 2, samples);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < samples; ++i)
                audio.setSample(c, i, tone(position + i, c));
            if (hostBypass) p->processBlockBypassed(audio, midi);
            else p->processBlock(audio, midi);
            if (position + samples > measureFrom) {
                for (int c = 0; c < 2; ++c) for (int i = std::max(0, measureFrom - position); i < samples; ++i) {
                    const float out = audio.getSample(c, i);
                    require(std::isfinite(out), "Nonfinite Auto Level output");
                    maxError = std::max(maxError, std::abs(out - tone(position + i - latency, c) * scale));
                }
            }
            position += samples;
        }
        require(p->getLatencySamples() == latency && maxError < 2.e-4, (message + " (max error " + juce::String(maxError, 6) + ")").toRawUTF8());
    };
    // The quiet stereo tone hits the recalled +4 dB boost cap, plus +2 dB trim.
    checkAudio(gain(6), "Recalled Auto Level did not apply its wet gain");
    write(*p, id(U::autoLevelAmount), 0);
    checkAudio(gain(2), "Zero Amount did not remove correction while retaining trim");
    write(*p, trim, -3);
    checkAudio(gain(-3), "Output Trim automation did not reach wet audio");
    write(*p, id(U::autoLevelAmount), 100);
    write(*p, trim, 2);
    write(*p, fxParameterId(slot, "Mix"), 50);
    checkAudio((1 + gain(6)) * .5, "Auto Level Mix was not a linear dry/wet blend");

    // Force actual nonzero latency without removing Auto Level from the route.
    p->releaseResources();
    write(*p, "leadPitch", 7);
    p->prepareToPlay(rate, maxBlock);
    latency = p->getLatencySamples();
    require(latency > 0, "Host bypass fixture did not reserve latency");
    position = 0;
    checkAudio(1, "Host bypass did not return latency-aligned dry", true);
}

void benchmarkAutoLevel() {
    using Clock = std::chrono::steady_clock;
    constexpr int rate = 48000, measurements = 2048, period = 256;
    struct Instance {
        std::unique_ptr<Processor> processor = std::make_unique<Processor>();
        juce::AudioBuffer<float> audio;
        juce::MidiBuffer midi;
        explicit Instance(int block) : audio(2, block) {}
    };
    std::array<std::array<float, period>, 2> input{};
    for (int i = 0; i < period; ++i) {
        input[0][i] = float(.04 * std::sin(2 * pi * 2 * i / period));
        input[1][i] = float(.035 * std::sin(2 * pi * 3 * i / period));
    }
    std::puts("route,instances,block,budget_us,mean_us,p95_us,p99_us,max_us,mean_budget_pct,p95_budget_pct,over_budget");
    for (int block : {64, 256}) for (int count : {1, 10, 32}) for (bool wet : {false, true}) {
        const Graph route = wet
            ? Graph{{{1, NodeType::lead}, {100, NodeType::autoLevel}, {13, NodeType::output}}, {{1, 100, 0}, {100, 13, 0}}}
            : Graph{{{1, NodeType::lead}, {13, NodeType::output}}, {{1, 13, 0}}};
        std::vector<std::unique_ptr<Instance>> instances;
        for (int i = 0; i < count; ++i) {
            auto instance = std::make_unique<Instance>(block);
            auto& p = *instance->processor;
            juce::String error;
            const bool accepted = p.setRoutingGraph(route, error);
            require(accepted, error.toRawUTF8());
            const auto settings = p.settings();
            require(!settings.levelOn && !settings.doubleOn && !settings.formantOn && !settings.bypass,
                "Benchmark enabled processing outside the requested route");
            p.prepareToPlay(rate, block);
            require(p.getLatencySamples() == 0, "Unexpected latency in benchmark route");
            instances.push_back(std::move(instance));
        }
        int phase = 0;
        const auto renderBlock = [&] {
            for (auto& instance : instances)
                for (int c = 0; c < 2; ++c)
                    instance->audio.copyFrom(c, 0, input[c].data() + phase, block);
            phase = (phase + block) % period;
            const auto start = Clock::now();
            for (auto& instance : instances)
                instance->processor->processBlock(instance->audio, instance->midi);
            return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        };
        const auto checkOutput = [&] {
            const int previousPhase = (phase + period - block) % period;
            for (const auto& instance : instances) {
                double inputEnergy = 0, outputEnergy = 0;
                for (int c = 0; c < 2; ++c) for (int i = 0; i < block; ++i) {
                    const float x = input[c][previousPhase + i], y = instance->audio.getSample(c, i);
                    require(std::isfinite(y), "Nonfinite benchmark output");
                    if (!wet) require(x == y, "Dry benchmark route changed its input");
                    inputEnergy += double(x) * x;
                    outputEnergy += double(y) * y;
                }
                if (wet) require(outputEnergy > 2 * inputEnergy, "Benchmark did not exercise active Auto Level gain");
            }
        };
        for (int i = 0; i < rate * 4 / block; ++i) renderBlock();
        checkOutput();
        std::array<double, measurements> times{};
        for (auto& time : times) time = renderBlock();
        checkOutput();
        for (auto& instance : instances) instance->processor->releaseResources();
        std::sort(times.begin(), times.end());
        const auto percentile = [&](double p) { return times[size_t(std::ceil(p * times.size())) - 1]; };
        const auto mean = std::accumulate(times.begin(), times.end(), 0.) / times.size();
        const double budget = 1.e6 * block / rate;
        const auto misses = std::distance(std::upper_bound(times.begin(), times.end(), budget), times.end());
        std::printf("%s,%d,%d,%.2f,%.2f,%.2f,%.2f,%.2f,%.3f,%.3f,%td\n",
            wet ? "auto_level" : "dry", count, block, budget, mean, percentile(.95), percentile(.99), times.back(),
            100 * mean / budget, 100 * percentile(.95) / budget, misses);
        std::fflush(stdout);
    }
}

float excitation(int frame, double rate, int channel) {
    const double time = frame / rate, age = std::fmod(time, .37);
    const double envelope = std::exp(-24 * age) * (1 - std::exp(-800 * age));
    return float(.2 * (channel ? .8 : 1) * envelope
        * (std::sin(2 * pi * 173 * time) + .3 * std::sin(2 * pi * 1091 * time + (channel ? .23 : 0))));
}
struct Measurement {
    Meter input, all, active, tail, firstTail, finalTail;
    uint64_t hash = 14695981039346656037ull;
    float trim = 0;
    int latency = 0;
};
Measurement render(int preset, double rate, int channels, const juce::File& preferences) {
    auto owner = std::make_unique<Processor>();
    auto layout = owner->getBusesLayout();
    const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    layout.inputBuses.set(0, set); layout.outputBuses.set(0, set);
    require(owner->setBusesLayout(layout), "Requested mono/stereo layout rejected");
    PresetManager manager(*owner, preferences);
    success(manager.load({PresetManager::factoryNames()[preset], {}, preset}));
    Measurement result;
    result.trim = owner->parameters.getRawParameterValue("outputGain")->load();
    owner->prepareToPlay(rate, maxBlock);
    result.latency = owner->getLatencySamples();
    require(result.latency >= 0 && result.latency < int(rate), "Unexpected processor latency");
    juce::AudioBuffer<float> storage(channels, maxBlock);
    juce::MidiBuffer midi;
    for (int frame = 0; frame < int(rate * .25);) {
        const int count = std::min(maxBlock, int(rate * .25) - frame);
        juce::AudioBuffer<float> audio(storage.getArrayOfWritePointers(), channels, count);
        audio.clear(); owner->processBlock(audio, midi);
        for (int c = 0; c < channels; ++c) for (int i = 0; i < count; ++i) {
            result.all.add(audio.getSample(c, i));
            require(std::abs(audio.getSample(c, i)) < 1.e-8f, "Fresh preset generated audio from silence");
        }
        frame += count;
    }
    const int activeEnd = int(rate * 5), tailBegin = activeEnd + result.latency;
    const int end = int(rate * 20) + result.latency;
    size_t block = 0;
    for (int frame = 0; frame < end;) {
        const int count = std::min(blocks[block++ % blocks.size()], end - frame);
        juce::AudioBuffer<float> audio(storage.getArrayOfWritePointers(), channels, count);
        for (int c = 0; c < channels; ++c) for (int i = 0; i < count; ++i) {
            const float x = frame + i < activeEnd ? excitation(frame + i, rate, c) : 0;
            audio.setSample(c, i, x);
            if (frame + i < activeEnd) result.input.add(x);
        }
        owner->processBlock(audio, midi);
        for (int i = 0; i < count; ++i) for (int c = 0; c < channels; ++c) {
            const float y = audio.getSample(c, i);
            result.all.add(y);
            result.hash = (result.hash ^ std::bit_cast<uint32_t>(y)) * 1099511628211ull;
            const int position = frame + i;
            if (position >= result.latency && position < tailBegin) result.active.add(y);
            if (position >= tailBegin) result.tail.add(y);
            if (position >= tailBegin && position < tailBegin + int(rate)) result.firstTail.add(y);
            if (position >= end - int(rate)) result.finalTail.add(y);
        }
        frame += count;
    }
    owner->releaseResources();
    require(result.all.clipped == 0, "Factory sample peak reaches/exceeds 0 dBFS at documented input");
    require(result.active.rms() > 1.e-5, "Factory unexpectedly muted active audio");
    if (preset < PresetManager::originalFactoryCount)
        require(result.tail.rms() > 1.e-9, "Factory unexpectedly lost its delay/reverb tail");
    if (result.firstTail.rms() > 1.e-9)
        require(result.finalTail.rms() < result.firstTail.rms(), "Factory tail did not decay over 15 seconds");
    return result;
}

void validateVocalGlitchMidi(int latency) {
    struct PlayHead final : juce::AudioPlayHead {
        PositionInfo position;
        juce::Optional<PositionInfo> getPosition() const override { return position; }
    };
    constexpr int rate = 48000, blockSize = 64;
    constexpr double bpm = 150, beatsPerSample = bpm / (60 * rate);
    constexpr int quarterBeat = int(.25 / beatsPerSample + .5);
    constexpr int grab = 1824, fire = 2032, earlyGrid = 2008, launch = earlyGrid + quarterBeat;
    constexpr int pulseLength = 16, sliceMs = 10, sliceLength = rate * sliceMs / 1000;
    constexpr int replay = launch + sliceLength - pulseLength;
    constexpr int end = (launch + sliceLength + blockSize - 1) / blockSize * blockSize;
    constexpr int seekAt = (fire / blockSize + 1) * blockSize;
    require(latency <= grab - pulseLength, "Vocal Glitch fixture pulse would start before the render");

    Graph graph{{{1, NodeType::lead}, {100, NodeType::vocalGlitch}, {13, NodeType::output}},
        {{1, 100, 0}, {100, 13, 0}}};
    auto& node = graph.nodes[1]; // FX slot 1, enabled by default.
    node.mix = 1.f;
    node.creative[CreativeParameter::glitchLength] = sliceMs;
    node.creative[CreativeParameter::glitchPattern] = 1;
    node.creative[CreativeParameter::glitchGrid] = 1; // 1/16 note
    node.creative[CreativeParameter::glitchLayer] = 1;

    std::array<std::array<float, 2>, end> reference{};
    enum class Run { reference, launch, seek };
    for (const auto run : {Run::reference, Run::launch, Run::seek}) {
        PlayHead playHead;
        playHead.position.setBpm(bpm);
        playHead.position.setIsPlaying(true);
        auto processor = std::make_unique<Processor>(); // No modulators or assignments.
        processor->setPlayHead(&playHead);
        processor->prepareToPlay(rate, blockSize);
        juce::String error;
        require(processor->setRoutingGraph(graph, error), "Vocal Glitch routing graph rejected");
        require(!processor->routingRestartPending(), "Vocal Glitch graph requires a host restart");
        juce::AudioBuffer<float> audio(2, blockSize);
        juce::MidiBuffer midi;
        for (int frame = 0; frame < end; frame += blockSize) {
            // Fire falls after earlyGrid in the same block, so a block-start Fire lands one grid too early.
            const int hostFrame = frame + (run == Run::seek && frame >= seekAt ? quarterBeat : 0);
            playHead.position.setTimeInSamples(hostFrame);
            playHead.position.setPpqPosition(.25 + (hostFrame - earlyGrid) * beatsPerSample);
            midi.clear();
            if (run != Run::reference) {
                if (grab / blockSize == frame / blockSize)
                    midi.addEvent(juce::MidiMessage::noteOn(1, 36, 1.f), grab - frame);
                if (fire / blockSize == frame / blockSize)
                    midi.addEvent(juce::MidiMessage::noteOn(1, 37, 1.f), fire - frame);
            }
            audio.clear();
            for (int i = 0; i < blockSize; ++i) {
                // The pulse reaches Glitch in the same block as Grab, just before its MIDI offset.
                const int atNode = frame + i + latency;
                if (atNode >= grab - pulseLength && atNode < grab) {
                    audio.setSample(0, i, .25f);
                    audio.setSample(1, i, -.125f);
                }
            }
            processor->processBlock(audio, midi);
            require(processor->getLatencySamples() == latency, "Vocal Glitch changed plugin latency");
            for (int i = 0; i < blockSize; ++i) for (int c = 0; c < 2; ++c) {
                const int sample = frame + i;
                const float actual = audio.getSample(c, i);
                require(std::isfinite(actual), "Vocal Glitch produced nonfinite audio");
                if (run == Run::reference) {
                    reference[sample][c] = actual;
                } else {
                    const float delta = std::abs(actual - reference[sample][c]);
                    if (run == Run::launch && sample == replay)
                        require(delta > 1.e-3f, "Vocal Glitch missed the quantized MIDI replay onset");
                    if (run == Run::seek || sample < replay || sample >= replay + pulseLength)
                        require(delta < 1.e-6f, run == Run::seek ? "Vocal Glitch replay survived a transport seek"
                            : "Vocal Glitch changed audio outside the quantized replay window");
                }
            }
        }
        processor->releaseResources();
    }
}
}
int main(int argc, char** argv) {
    try {
        require(argc <= 2, "Usage: FactoryPresetAudioTests [factory-index | --validate | --benchmark-auto-level]");
        const bool validateOnly = argc == 2 && std::string_view(argv[1]) == "--validate";
        const bool benchmark = argc == 2 && std::string_view(argv[1]) == "--benchmark-auto-level";
        int selected = -1;
        if (argc == 2 && !validateOnly && !benchmark) {
            char* end = nullptr;
            const long value = std::strtol(argv[1], &end, 10);
            require(end != argv[1] && *end == '\0' && value >= 0 && value < PresetManager::factoryCount, "Invalid factory index");
            selected = int(value);
        }
        juce::ScopedJuceInitialiser_GUI init;
        juce::ScopedNoDenormals noDenormals;
        if (benchmark) {
            benchmarkAutoLevel();
            return 0;
        }
        TemporaryFolder files;
        const auto names = PresetManager::factoryNames();
        require(names.size() == PresetManager::factoryCount, "Factory name/recipe count differs");
        if (validateOnly) {
            auto processor = std::make_unique<Processor>();
            for (const auto* id : {"levelOn", "doubleOn", "formantOn", "choraleOn", "advancedOn", "bypass"})
                require(processor->parameters.getRawParameterValue(id)->load() == 0.0f, "Fresh instance enabled a feature or bypass");
            processor->prepareToPlay(48000, 64);
            juce::MidiBuffer midi;
            juce::AudioBuffer<float> audio(2, 64);
            const int latency = processor->getLatencySamples();
            for (int frame = 0; frame < latency + 128; frame += 64) {
                audio.clear();
                if (frame == 0) { audio.setSample(0, 0, .25f); audio.setSample(1, 0, -.125f); }
                processor->processBlock(audio, midi);
                for (int i = 0; i < 64; ++i) {
                    require(audio.getSample(0, i) == (frame + i == latency ? .25f : 0.f), "Fresh left channel is not latency-aligned dry");
                    require(audio.getSample(1, i) == (frame + i == latency ? -.125f : 0.f), "Fresh right channel is not latency-aligned dry");
                }
            }
            processor->releaseResources();
            PresetManager manager(*processor, files.root.getChildFile("isolated.settings"));
            for (int preset = 0; preset < names.size(); ++preset) {
                const auto result = manager.load({names[preset], {}, preset});
                if (result.failed()) std::fprintf(stderr, "%s: %s\n", names[preset].toRawUTF8(), result.getErrorMessage().toRawUTF8());
                success(result);
            }
            validateVocalGlitchMidi(latency);
            validateAutoLevel(files.root.getChildFile("auto-level.settings"));
            std::puts("PASS: Auto Level preset recall, wet gain, automation, Mix and latency-aligned bypass");
            std::puts("PASS: fresh stereo is latency-aligned dry; all factory patches load; Vocal Glitch MIDI quantizes and cancels on seek without changing latency");
            return 0;
        }
        std::puts("preset,rate,channels,trim_db,latency,input_peak_dbfs,input_rms_dbfs,output_peak_dbfs,active_rms_dbfs,tail_peak_dbfs,tail_rms_dbfs,first_tail_rms_dbfs,final_tail_rms_dbfs,clipped_samples,hash");
        int cases = 0;
        for (int preset = 0; preset < names.size(); ++preset)
            for (double rate : {44100., 48000., 96000.}) for (int channels : {1, 2}) {
                if (selected >= 0 && preset != selected) continue;
                std::fprintf(stderr, "Measuring %s %.0f Hz %dch\n", names[preset].toRawUTF8(), rate, channels);
                const auto a = render(preset, rate, channels, files.root.getChildFile("isolated.settings"));
                const auto b = render(preset, rate, channels, files.root.getChildFile("isolated.settings"));
                require(a.hash == b.hash && a.all.energy == b.all.energy && a.all.peak == b.all.peak,
                    "Fresh identical preset renders are not deterministic");
                std::printf("%s,%.0f,%d,%.3f,%d,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%llu,%016llx\n",
                    names[preset].toRawUTF8(), rate, channels, a.trim, a.latency,
                    db(a.input.peak), db(a.input.rms()), db(a.all.peak), db(a.active.rms()),
                    db(a.tail.peak), db(a.tail.rms()), db(a.firstTail.rms()), db(a.finalTail.rms()),
                    static_cast<unsigned long long>(a.all.clipped), static_cast<unsigned long long>(a.hash));
                std::fflush(stdout); ++cases;
            }
        std::fprintf(stderr, "PASS: %d factory/rate/layout cases, %d renders, finite unclipped output and decaying tails; deterministic fresh repeats. No listening check.\n", cases, cases * 2);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what()); return 1;
    }
}
