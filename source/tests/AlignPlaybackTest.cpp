#include "../src/AlignPlayback.h"
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

int main() {
    try {
        constexpr unsigned rate = 8000;
        auto left = std::make_shared<std::vector<float>>(rate);
        auto right = std::make_shared<std::vector<float>>(rate);
        for (size_t i = 0; i < rate; ++i) {
            (*left)[i] = .4f * float(std::sin(i * 2.0 * std::numbers::pi * 200.0 / rate));
            (*right)[i] = .2f * float(std::sin(i * 2.0 * std::numbers::pi * 300.0 / rate));
        }
        heaven::align::ReferenceClip a{"one", 0, 2, 0, 1, rate, left};
        a.rightSamples = right;
        auto b = a; b.id = "two"; b.beat = 2000000;
        std::array<heaven::align::ReferenceLane, 8> lanes;
        lanes[0] = {a, b};
        auto playback = vocalstack::AlignPlayback::render(lanes, rate, 120);
        if (!playback || playback->lanes[0].clips.size() != 2 || !playback->lanes[0].assigned)
            throw std::runtime_error("sparse clips not rendered independently");
        const auto inGap = playback->sample(0, 1000000);
        if (inGap[0] != 0 || inGap[1] != 0) throw std::runtime_error("gap was not silent");
        auto expected = heaven::align::renderReferenceStereo({a}, 0, 2, rate, [](double beat) { return beat / 2; });
        const auto actual = playback->sample(0, .5);
        if (std::abs(actual[0] - expected.first[2000]) > 1e-5f ||
            std::abs(actual[1] - expected.second[2000]) > 1e-5f)
            throw std::runtime_error("stereo playback differs from rendered timeline");
        const auto later = playback->sample(0, 2000000.5);
        if (std::abs(actual[0] - later[0]) > 1e-5f || std::abs(actual[1] - later[1]) > 1e-5f)
            throw std::runtime_error("distant clip differs");
        heaven::align::ReferenceClip container;
        container.id = "container";
        container.beats = 4;
        container.container = true;
        container.events = {a};
        lanes[1] = {container};
        heaven::align::TempoMap tempo;
        tempo.observe({0, 0, 120});
        tempo.observe({1, .5, 90});
        const auto mapped = vocalstack::AlignPlayback::render(lanes, rate, 120, &tempo);
        if (!mapped) throw std::runtime_error("mapped playback failed");
        expected = heaven::align::renderReferenceStereo({container}, 0, 4, rate,
            [&tempo](double beat) { return tempo.secondsAt(beat); });
        const double mappedBeat = 1.375;
        const auto frame = size_t(std::llround(tempo.secondsAt(mappedBeat) * rate));
        bool present = false;
        const auto mappedSample = mapped->sample(1, mappedBeat, &present);
        if (!present || std::abs(mappedSample[0] - expected.first[frame]) > 1e-5f
            || std::abs(mappedSample[1] - expected.second[frame]) > 1e-5f)
            throw std::runtime_error("tempo-mapped stereo playback differs from export");
        mapped->sample(1, 3.0, &present);
        if (present) throw std::runtime_error("container gap reported audio presence");
        vocalstack::AlignPlaybackExchange exchange;
        exchange.publish(std::move(playback));
        const auto* held = exchange.acquire();
        exchange.publish(std::make_unique<vocalstack::AlignPlayback>());
        exchange.collect();
        if (!held || held->lanes[0].clips.size() != 2) throw std::runtime_error("snapshot reclaimed while acquired");
        exchange.release();
        exchange.collect();
        std::cout << "Align playback tests passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
