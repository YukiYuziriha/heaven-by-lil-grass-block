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
void deltaPower() {
    const auto floor = harmonicPowerBoundaries(-96, {-96, -100, NAN, -96});
    for (float db : floor) require(db == -96, "Silent order must have no strip");
    const auto levels = harmonicPowerBoundaries(-20, {-20, -40, -96, -30});
    require(std::abs(levels[0] + 20) < .001f && std::abs(levels[1] - float(10 * std::log10(.02))) < .001f,
            "Added harmonic power must accumulate above the dry input");
    require(levels[2] == levels[3] && levels[4] > levels[3], "Silent order must not create visible delta thickness");
}
void controls() {
    auto owner = std::make_unique<Processor>();
    Graph graph{{{1, NodeType::lead}, {100, NodeType::harmonics}, {13, NodeType::output}},
        {{1, 100, 0}, {100, 13, 0}}};
    juce::String error;
    require(owner->setRoutingGraph(graph, error), "Harmonics UI graph rejected");
    for (auto id : {"levelOn", "doubleOn", "formantOn"}) owner->parameters.getParameter(id)->setValueNotifyingHost(0.f);
    owner->prepareToPlay(48000, 137);
    int sampleOffset = 0;
    juce::MidiBuffer audioMidi;
    const auto refreshGraph = [&] {
        juce::AudioBuffer<float> audio(2, 137);
        for (int block = 0; block < 128; ++block) {
            for (int c = 0; c < 2; ++c)
                for (int j = 0; j < audio.getNumSamples(); ++j) {
                    const float phase = float(sampleOffset + j) * .0261799388f;
                    audio.setSample(c, j, .30f * std::cos(phase) + .05f * std::sin(phase * 5));
                }
            owner->processBlock(audio, audioMidi);
            sampleOffset += audio.getNumSamples();
        }
        juce::Thread::sleep(40);
        juce::Timer::callPendingTimersSynchronously();
    };
    guiTestDisplay::enumerate();
    for (int theme = 0; theme < 4; ++theme) for (bool inspector : {false, true}) for (int width : {220, 540, 855}) {
        owner->setSkin(theme);
        HarmonicsPanel panel(*owner, 1);
        panel.getProperties().set(vocalstackThemeProperty, theme);
        panel.setNeon(theme == 1);
        panel.setInspectorLayout(inspector);
        panel.setSize(width, width == 855 ? 680 : 420);
        guiTestDisplay::attach(panel);
        const auto focus = juce::Component::getCurrentlyFocusedComponent();
        require(panel.findChildWithID("harmonicsControlsViewport") == nullptr, "Harmonics must not need a control viewport");
        auto* response = dynamic_cast<HarmonicsGraph*>(panel.revealParameter(harmonicsParameterId(1, size_t(HarmonicsParameter::pitchLow))));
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
        const auto xFor = [&](float hz) { return 8.f + float(response->getWidth() - 16) * std::log10(hz / 20) / 3; };
        const juce::Point<float> start{xFor(100), float(response->getHeight()) * .5f}, end{xFor(150), float(response->getHeight()) * .5f};
        response->mouseDown(mouse(start, start, false));
        response->mouseDrag(mouse(end, start, true));
        response->mouseUp(mouse(end, start, true));
        require(std::abs(owner->settings().fxSettings[1].harmonics[HarmonicsParameter::pitchLow] - 150) < 1.f,
                "Harmonics pitch-search edge did not update host parameter");
        // A collapsed search zone must still be expandable from either edge.
        write(*owner, 1, HarmonicsParameter::pitchLow, 200);
        write(*owner, 1, HarmonicsParameter::pitchHigh, 200);
        const juce::Point<float> badgeStart{xFor(200) + 10, 14}, badgeEnd{badgeStart.x + xFor(300) - xFor(200), badgeStart.y};
        response->mouseDown(mouse(badgeStart, badgeStart, false));
        response->mouseDrag(mouse(badgeEnd, badgeStart, true));
        response->mouseUp(mouse(badgeEnd, badgeStart, true));
        require(std::abs(owner->settings().fxSettings[1].harmonics[HarmonicsParameter::pitchHigh] - 300) < 1.f &&
                std::abs(owner->settings().fxSettings[1].harmonics[HarmonicsParameter::pitchLow] - 200) < 1.f,
                "Coincident pitch bounds must be independently draggable from their badges");
        write(*owner, 1, HarmonicsParameter::pitchLow, 200);
        write(*owner, 1, HarmonicsParameter::pitchHigh, 200);
        const juce::Point<float> edgeStart{xFor(200) + 2, float(response->getHeight()) * .6f}, edgeEnd{edgeStart.x + xFor(350) - xFor(200), edgeStart.y};
        response->mouseDown(mouse(edgeStart, edgeStart, false));
        response->mouseDrag(mouse(edgeEnd, edgeStart, true));
        response->mouseUp(mouse(edgeEnd, edgeStart, true));
        require(std::abs(owner->settings().fxSettings[1].harmonics[HarmonicsParameter::pitchHigh] - 350) < 1.f,
                "Right side of a collapsed search zone must move its upper limit");
        write(*owner, 1, HarmonicsParameter::pitchLow, 150);
        write(*owner, 1, HarmonicsParameter::pitchHigh, 400);
        require(juce::Component::getCurrentlyFocusedComponent() == focus, "Harmonics graph claimed host keyboard focus");
        write(*owner, 1, HarmonicsParameter::pitchTracking, 0);
        for (size_t field = 0; field < harmonicsParameterCount; ++field) {
            auto* control = panel.revealParameter(harmonicsParameterId(1, field));
            require(control && control->getWidth() > 0 && control->getHeight() > 0,
                "Harmonics control missing or collapsed at supported width");
            require(control->isShowing() && panel.getLocalBounds().contains(panel.getLocalArea(control, control->getLocalBounds())),
                "Revealed Harmonics control must be visible and contained in the panel");
            require(!control->getWantsKeyboardFocus(), "Harmonics control claimed host keyboard focus");
            if (field <= size_t(HarmonicsParameter::strength)) {
                auto* fader = dynamic_cast<juce::Slider*>(control);
                require(fader && fader->getSliderStyle() == (field < 5 ? juce::Slider::LinearVertical : juce::Slider::LinearHorizontal),
                    "Harmonic levels and shaping must use vertical and horizontal faders respectively");
                require(response->isShowing(), "Switching control banks must keep graph available");
                if (field < 5) {
                    require(fader->getTextFromValue(-95.9) == "-95.9" && std::abs(fader->getValueFromText("-24.35") + 24.35) < .001,
                        "Narrow display must preserve precise numeric entry");
                }
                const auto faderArea = panel.getLocalArea(fader, fader->getLocalBounds());
                const auto graphArea = panel.getLocalArea(response, response->getLocalBounds());
                require(!faderArea.intersects(graphArea), "Harmonics faders must not overlap graph");
                if (field == size_t(HarmonicsParameter::h2) || field == size_t(HarmonicsParameter::drive)) {
                    const auto image = fader->createComponentSnapshot(fader->getLocalBounds());
                    const auto rail = fader->getLookAndFeel().getSliderLayout(*fader).sliderBounds;
                    const int position = juce::roundToInt(fader->getPositionOfValue(fader->getValue()));
                    const bool vertical = field < 5;
                    const int x = vertical ? rail.getCentreX() : position;
                    const int y = vertical ? position : rail.getCentreY();
                    const auto expected = fader->findColour(juce::Slider::trackColourId);
                    const auto filled = [&](int px, int py) {
                        const auto pixel = image.getPixelAt(px, py);
                        return pixel.getAlpha() > 200 && std::abs(int(pixel.getRed()) - int(expected.getRed())) < 25
                            && std::abs(int(pixel.getGreen()) - int(expected.getGreen())) < 25
                            && std::abs(int(pixel.getBlue()) - int(expected.getBlue())) < 25;
                    };
                    require(filled(x - 5, y - 5) && filled(x + 4, y - 5), "Harmonics fader handles must have square corners");
                    if (vertical) {
                        const int railY = juce::jmin(rail.getBottom() - 3, y + 13);
                        require(filled(x - 5, railY) && filled(x + 4, railY), "Vertical fader track must match the square handle width");
                    }
                }
            }
        }
        auto* button = dynamic_cast<juce::Button*>(panel.revealParameter(harmonicsParameterId(1, size_t(HarmonicsParameter::soloH2))));
        require(button != nullptr, "Harmonics solo button missing");
        require(dynamic_cast<modulationui::PanelStyle*>(&button->getLookAndFeel()) != nullptr,
            "Harmonics buttons must use the scoped square control style");
        button->setToggleState(true, juce::sendNotificationSync);
        verifyParameter(*owner, 1, size_t(HarmonicsParameter::soloH2), 1);
        require(juce::Component::getCurrentlyFocusedComponent() == focus, "Harmonics solo claimed host keyboard focus");
        button->setToggleState(false, juce::sendNotificationSync);
        const auto snapshotDirectory = juce::SystemStats::getEnvironmentVariable("HEAVEN_HARMONICS_SNAPSHOTS", {});
        for (size_t field : {size_t(HarmonicsParameter::pitchLow), size_t(HarmonicsParameter::h1), size_t(HarmonicsParameter::drive)}) {
            panel.revealParameter(harmonicsParameterId(1, field));
            if (field == size_t(HarmonicsParameter::pitchLow)) write(*owner, 1, HarmonicsParameter::pitchTracking, 1);
            if (snapshotDirectory.isNotEmpty()) refreshGraph();
            const auto snapshot = panel.createComponentSnapshot(panel.getLocalBounds());
            require(snapshot.isValid(), "Harmonics panel snapshot failed");
            if (snapshotDirectory.isNotEmpty()) {
                auto directory = juce::File(snapshotDirectory);
                require(directory.createDirectory().wasOk(), "Snapshot directory unavailable");
                auto file = directory.getChildFile("offscreen-skin" + juce::String(theme) + "-inspector" + juce::String(int(inspector))
                    + "-width" + juce::String(width) + "-field" + juce::String(int(field)) + ".png");
                file.deleteFile();
                juce::FileOutputStream stream(file);
                require(stream.openedOk() && juce::PNGImageFormat().writeImageToStream(snapshot, stream), "Snapshot output failed");
            }
        }
        write(*owner, 1, HarmonicsParameter::pitchTracking, 0);
        panel.removeFromDesktop();
    }
    owner->releaseResources();
}
}
int main() {
    try {
        juce::ScopedJuceInitialiser_GUI gui;
        stateAndAudio();
        rangeAndTelemetry();
        deltaPower();
        controls();
        std::cout << "Harmonics host and UI checks passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
