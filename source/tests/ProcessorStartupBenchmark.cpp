#include "PluginProcessor.h"
#include <chrono>
#include <iostream>
#include <memory>
#include <vector>

int main() {
    juce::ScopedJuceInitialiser_GUI initialise;
    using Clock = std::chrono::steady_clock;
    constexpr int instances = 26, blockSize = 256;
    constexpr double sampleRate = 48000;
    auto source = std::make_unique<vocalstack::Processor>();
    auto* doubleOn = source->parameters.getParameter("doubleOn");
    if (!doubleOn) return 1;
    doubleOn->setValueNotifyingHost(1.f);
    juce::MemoryBlock state;
    source->getStateInformation(state);
    source.reset();
    std::vector<std::unique_ptr<vocalstack::Processor>> processors;
    processors.reserve(instances);
    const auto measure = [](const char* label, auto action) {
        const auto start = Clock::now();
        action();
        std::cout << label << ": "
                  << std::chrono::duration<double, std::milli>(Clock::now() - start).count()
                  << " ms\n";
    };
    measure("Construct", [&] {
        for (int i = 0; i < instances; ++i)
            processors.push_back(std::make_unique<vocalstack::Processor>());
    });
    measure("Restore", [&] {
        for (auto& processor : processors)
            processor->setStateInformation(state.getData(), int(state.getSize()));
    });
    measure("Prepare", [&] {
        for (auto& processor : processors)
            processor->prepareToPlay(sampleRate, blockSize);
    });
    for (auto& processor : processors) processor->releaseResources();
}
