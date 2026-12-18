#include "PluginProcessor.h"
#include "HarmonicsPanel.h"
#include "MainBusFxRack.h"
#include "GuiTestDisplay.h"
#include <iostream>
#include <stdexcept>

using namespace vocalstack;
namespace {
void require(bool valid, const char* message) { if (!valid) throw std::runtime_error(message); }
void verifyParameter(Processor& owner, size_t slot, size_t field, float value) {
    const auto id = harmonicsParameterId(slot, field);
    auto* parameter = owner.parameters.getParameter(id);
    require(parameter != nullptr && parameter->getParameterIndex() == int(harmonicsParameterIndex(slot, field)),
        "Harmonics host identity or append order changed");
    require(std::abs(owner.settings().fxSettings[slot].harmonics.values[field] - value) < .001f,
        "Harmonics settings bridge or recall changed the value");
}
void write(Processor& owner, size_t slot, HarmonicsParameter field, float value) {
    auto* parameter = owner.parameters.getParameter(harmonicsParameterId(slot, size_t(field)));
    require(parameter != nullptr, "Harmonics parameter missing");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    verifyParameter(owner, slot, size_t(field), value);
}
void stateAndAudio() {
    auto owner = std::make_unique<Processor>();
    static_assert(harmonicsParameterStart == 4339 && int(NodeType::harmonics) == 31);
    require(owner->getParameters().size() == 4834, "Harmonics host parameter count");
    for (size_t slot = 1; slot <= 15; ++slot) for (size_t field = 0; field < harmonicsParameterCount; ++field)
        verifyParameter(*owner, slot, field, harmonicsParameters[field].defaultValue);
    Graph graph{{{1, NodeType::lead}, {100, NodeType::harmonics}, {13, NodeType::output}},
        {{1, 100, 0}, {100, 13, 0}}};
    juce::String error;
    require(owner->setRoutingGraph(graph, error), "Harmonics graph rejected");
    write(*owner, 1, HarmonicsParameter::h1, -96);
    write(*owner, 1, HarmonicsParameter::h2, -3);
    write(*owner, 1, HarmonicsParameter::soloH2, 1);
    write(*owner, 1, HarmonicsParameter::pitchTracking, 1);
    write(*owner, 1, HarmonicsParameter::pitchLow, 70);
    write(*owner, 1, HarmonicsParameter::pitchHigh, 350);
    require(owner->setHarmonicsMatch(1, true, error), "Harmonics Match request rejected");
    auto copy = std::make_unique<Processor>();
    juce::MemoryBlock state; owner->getStateInformation(state);
    copy->setStateInformation(state.getData(), int(state.getSize()));
    require(copy->harmonicsMatch(1), "Harmonics Match binary recall failed");
    verifyParameter(*copy, 1, size_t(HarmonicsParameter::h2), -3);
    verifyParameter(*copy, 1, size_t(HarmonicsParameter::soloH2), 1);
    verifyParameter(*copy, 1, size_t(HarmonicsParameter::pitchTracking), 1);
    verifyParameter(*copy, 1, size_t(HarmonicsParameter::pitchLow), 70);
    verifyParameter(*copy, 1, size_t(HarmonicsParameter::pitchHigh), 350);
    require(copy->pasteSettings(owner->settingsText()), "Harmonics text state rejected");
    require(copy->harmonicsMatch(1), "Harmonics Match text recall failed");
    require(copy->setHarmonicsMatch(1, false, error), "Harmonics minimal-mode request rejected");
    write(*copy, 1, HarmonicsParameter::pitchTracking, 0);
    for (bool stack : {false, true}) {
        if (stack) {
            const auto rack = mainBusFx::add(defaultGraph(false), NodeType::harmonics);
            require(rack.changed && copy->setRoutingGraph(rack.graph, error), "Harmonics Stack insertion rejected");
            write(*copy, 1, HarmonicsParameter::h1, -96);
            write(*copy, 1, HarmonicsParameter::h2, -3);
            write(*copy, 1, HarmonicsParameter::soloH2, 1);
        }
        for (const int channels : {1, 2}) {
            auto buses = copy->getBusesLayout();
            const auto channelSet = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
            buses.inputBuses.set(0, channelSet); buses.outputBuses.set(0, channelSet);
            require(copy->setBusesLayout(buses), "Harmonics host mono/stereo layout rejected");
            for (auto id : {"levelOn", "doubleOn", "formantOn"}) copy->parameters.getParameter(id)->setValueNotifyingHost(0.f);
            copy->prepareToPlay(48000, 137);
            juce::MidiBuffer midi;
            constexpr int blocks[]{1, 7, 137, 83, 64, 11};
            double energy = 0, harmonicReal = 0, harmonicImag = 0;
            int offset = 0, measured = 0;
            for (int i = 0; i < 500; ++i) {
                const int count = blocks[i % 6];
                juce::AudioBuffer<float> audio(channels, count);
                for (int c = 0; c < channels; ++c) for (int j = 0; j < count; ++j)
                    audio.setSample(c, j, .15f * std::cos(float(offset + j) * .0104719755f));
                copy->processBlock(audio, midi);
                for (int c = 0; c < channels; ++c) for (int j = 0; j < count; ++j) {
                    const float sample = audio.getSample(c, j);
                    require(std::isfinite(sample) && std::abs(sample) < 4, "Harmonics host rendered invalid audio");
                    energy += sample * sample;
                    if (c == 0 && offset + j >= 12000) {
                        const double phase = double(offset + j) * .02094395102;
                        harmonicReal += sample * std::cos(phase); harmonicImag += sample * std::sin(phase);
                        ++measured;
                    }
                }
                offset += count;
            }
            require(energy > .001, "Harmonics host wet signal unexpectedly silent");
            require(measured > 0 && 2 * std::hypot(harmonicReal, harmonicImag) / measured > .02,
                "Harmonics host failed to generate H2 through Stack/Routing");
            copy->reset();
            juce::AudioBuffer<float> silence(channels, 137); silence.clear();
            copy->processBlock(silence, midi);
            require(silence.getMagnitude(0, 137) == 0, "Harmonics host reset leaked audio");
            copy->releaseResources();
        }
    }
}
void rangeAndTelemetry() {
    auto owner = std::make_unique<Processor>();
    Graph graph{{{1, NodeType::lead}, {100, NodeType::harmonics}, {13, NodeType::output}},
        {{1, 100, 0}, {100, 13, 0}}};
    juce::String error;
    require(owner->setRoutingGraph(graph, error), "Harmonics telemetry graph rejected");
    for (auto id : {"levelOn", "doubleOn", "formantOn"}) owner->parameters.getParameter(id)->setValueNotifyingHost(0.f);
    write(*owner, 1, HarmonicsParameter::pitchTracking, 1);
    write(*owner, 1, HarmonicsParameter::pitchLow, 150);
    write(*owner, 1, HarmonicsParameter::pitchHigh, 250);
    write(*owner, 1, HarmonicsParameter::band1Frequency, 90);
    write(*owner, 1, HarmonicsParameter::band1Bandwidth, 2);
    write(*owner, 1, HarmonicsParameter::h1, -96);
    owner->prepareToPlay(48000, 137);
    owner->retainFxMonitor(1);
    int offset = 0;
    juce::MidiBuffer midi;
    const auto render = [&] {
        juce::AudioBuffer<float> audio(2, 137);
        for (int block = 0; block < 160; ++block) {
            for (int c = 0; c < 2; ++c)
                for (int j = 0; j < audio.getNumSamples(); ++j)
                    audio.setSample(c, j, .15f * std::cos(float(offset + j) * .0261799388f));
            owner->processBlock(audio, midi);
            offset += audio.getNumSamples();
        }
        FxMonitorFrame frame;
        require(owner->readFxMonitor(1, frame) && frame.bandCount == 4, "Missing H2-H5 monitor windows");
        return frame;
    };
    const auto tracked = render();
    require(std::abs(tracked.harmonicsPitchHz - 200) < 1 && std::abs(tracked.harmonicsBand1CutoffHz - 400) < 3,
        "Pitch search and effective low-pass cutoff must be reported independently");
    require(tracked.bandRms[0] > .001f, "Generated H2 telemetry unexpectedly silent");
    write(*owner, 1, HarmonicsParameter::pitchLow, 80);
    write(*owner, 1, HarmonicsParameter::pitchHigh, 120);
    const auto fallback = render();
    require(fallback.harmonicsPitchHz == 0 && std::abs(fallback.harmonicsBand1CutoffHz - 180) < 3,
        "Excluded pitch should restore manual low-pass cutoff without tracking a subharmonic");
    auto* mix = owner->parameters.getParameter(fxParameterId(1, "Mix"));
    mix->setValueNotifyingHost(mix->convertTo0to1(0));
    const auto dry = render();
    for (auto rms : dry.bandRms) require(rms == 0, "Dry mix must silence all harmonic delta telemetry");
    owner->releaseFxMonitor(1);
    owner->releaseResources();
}
void controls() {
    auto owner = std::make_unique<Processor>();
    Graph graph{{{1, NodeType::lead}, {100, NodeType::harmonics}, {13, NodeType::output}},
        {{1, 100, 0}, {100, 13, 0}}};
    juce::String error;
    require(owner->setRoutingGraph(graph, error), "Harmonics UI graph rejected");
    guiTestDisplay::enumerate();
    for (int theme = 0; theme < 4; ++theme) for (bool inspector : {false, true}) for (int width : {220, 540}) {
        owner->setSkin(theme);
        HarmonicsPanel panel(*owner, 1);
        panel.getProperties().set(vocalstackThemeProperty, theme);
        panel.setNeon(theme == 1);
        panel.setInspectorLayout(inspector);
        panel.setSize(width, 420);
        guiTestDisplay::attach(panel);
        const auto focus = juce::Component::getCurrentlyFocusedComponent();
        auto* viewport = dynamic_cast<juce::Viewport*>(panel.findChildWithID("harmonicsControlsViewport"));
        require(viewport != nullptr && viewport->getViewedComponent() != nullptr, "Harmonics controls viewport missing");
        auto* response = dynamic_cast<HarmonicsGraph*>(viewport->getViewedComponent()->findChildWithID("harmonicsGraph"));
        require(response && response->getWidth() > 0 && response->getHeight() > 100 && !response->getWantsKeyboardFocus(),
                "Harmonics graph missing, collapsed or capturing keyboard focus");
        write(*owner, 1, HarmonicsParameter::pitchTracking, 1);
        write(*owner, 1, HarmonicsParameter::pitchLow, 100);
        write(*owner, 1, HarmonicsParameter::pitchHigh, 400);
        require(response->createComponentSnapshot(response->getLocalBounds()).isValid(), "Harmonics graph snapshot failed");
        const auto mouse = [&](juce::Point<float> pt, juce::Point<float> down, bool dragged) {
            const auto time = juce::Time::getCurrentTime();
            return juce::MouseEvent{juce::Desktop::getInstance().getMainMouseSource(), pt,
                juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1, 0, 0, 0, 0,
                response, response, time, down, time, 1, dragged};
        };
        const auto xFor = [&](float hz) { return 31.f + float(response->getWidth() - 62) * std::log10(hz / 20) / 3; };
        const juce::Point<float> start{xFor(100), 30}, end{xFor(150), 30};
        response->mouseDown(mouse(start, start, false));
        response->mouseDrag(mouse(end, start, true));
        response->mouseUp(mouse(end, start, true));
        require(std::abs(owner->settings().fxSettings[1].harmonics[HarmonicsParameter::pitchLow] - 150) < 1.f,
                "Harmonics pitch-search edge did not update host parameter");
        require(juce::Component::getCurrentlyFocusedComponent() == focus, "Harmonics graph claimed host keyboard focus");
        write(*owner, 1, HarmonicsParameter::pitchTracking, 0);
        for (size_t field = 0; field < harmonicsParameterCount; ++field) {
            auto* control = panel.revealParameter(harmonicsParameterId(1, field));
            require(control && control->getWidth() > 0 && control->getHeight() > 0,
                "Harmonics control missing or collapsed at supported width");
            require(!control->getWantsKeyboardFocus(), "Harmonics control claimed host keyboard focus");
        }
        auto* button = dynamic_cast<juce::Button*>(panel.revealParameter(harmonicsParameterId(1, size_t(HarmonicsParameter::soloH2))));
        require(button != nullptr, "Harmonics solo button missing");
        button->setToggleState(true, juce::sendNotificationSync);
        verifyParameter(*owner, 1, size_t(HarmonicsParameter::soloH2), 1);
        require(juce::Component::getCurrentlyFocusedComponent() == focus, "Harmonics solo claimed host keyboard focus");
        button->setToggleState(false, juce::sendNotificationSync);
        require(panel.createComponentSnapshot(panel.getLocalBounds()).isValid(), "Harmonics panel snapshot failed");
        panel.removeFromDesktop();
    }
}
}
int main() {
    try {
        juce::ScopedJuceInitialiser_GUI gui;
        stateAndAudio();
        rangeAndTelemetry();
        controls();
        std::cout << "Harmonics host and UI checks passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
