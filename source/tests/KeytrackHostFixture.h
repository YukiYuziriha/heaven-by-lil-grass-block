#pragma once

#include "../src/FilterMotionState.h"
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

namespace keytrackHost {

constexpr int frames = 512;
constexpr double rate = 48000.;
constexpr int noNote = -1;
constexpr int referenceKey = 48, highKey = 72;
constexpr int eventOffset = 73;

inline std::string preset(bool envelope) {
    vocalstack::FilterMotionSettings motion;
    if (envelope)
        motion.envelope = {true, 24.f, 8.f, 0.f, 0.f, 100.f, 24.f};
    else
        motion.keytrack = motion.track.enabled = true;

    std::string xml =
        "<VocalStack><PARAM id=\"levelOn\" value=\"0\"/><PARAM id=\"doubleOn\" value=\"0\"/>"
        "<PARAM id=\"formantOn\" value=\"0\"/><PARAM id=\"globalMix\" value=\"100\"/>"
        "<PARAM id=\"fx1On\" value=\"1\"/><PARAM id=\"fx1Mix\" value=\"100\"/>"
        "<PARAM id=\"fx1EqBand1On\" value=\"1\"/><PARAM id=\"fx1EqBand1Mode\" value=\"0\"/>"
        "<PARAM id=\"fx1EqBand1Frequency\" value=\"900\"/><PARAM id=\"fx1EqBand1Gain\" value=\"18\"/>"
        "<PARAM id=\"fx1EqBand1Q\" value=\"2\"/>"
        "<RoutingGraph><Node id=\"1\" type=\"0\"/><Node id=\"100\" type=\"7\"/><Node id=\"13\" type=\"5\"/>"
        "<Link source=\"1\" destination=\"100\"/><Link source=\"100\" destination=\"13\"/>"
        "</RoutingGraph><FilterMotion version=\"1\"><Slot index=\"1\" values=\"";
    const auto fields = vocalstack::packFilterMotion(motion);
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i != 0) xml += ',';
        xml += std::to_string(int(fields[i]));
    }
    return xml + "\"/></FilterMotion></VocalStack>";
}

inline void fill(std::array<std::array<float, frames>, 2>& audio, int start) {
    for (int i = 0; i < frames; ++i)
        audio[0][i] = audio[1][i] = float(.04 * std::sin(6.283185307179586 * 900 * (start + i) / rate));
}

// Measure only settled 900 Hz output (five blocks = exactly 48 cycles).
// Render the same tone during preroll, steady note hold, and after note-off.
template <typename Process>
std::array<double, 3> measure(int key, Process process) {
    constexpr int blocksPerPhase = 40, measuredBlocks = 5;
    std::array<double, 3> rms{};
    for (int phase = 0; phase < 3; ++phase) {
        for (int block = 0; block < blocksPerPhase; ++block) {
            const int eventKey = phase > 0 && block == 0 ? key : noNote;
            const auto& output = process((phase * blocksPerPhase + block) * frames, eventKey, phase == 1);
            for (float sample : output) {
                if (!std::isfinite(sample)) throw std::runtime_error("keytrack output is not finite");
                if (block >= blocksPerPhase - measuredBlocks) rms[phase] += double(sample) * sample;
            }
        }
        rms[phase] = std::sqrt(rms[phase] / (measuredBlocks * frames));
    }
    return rms;
}

template <typename Render>
void verify(const char* format, Render render) {
    const auto require = [format](bool result, const char* message) {
        if (!result) throw std::runtime_error(std::string(format) + ": " + message);
    };
    const auto matchesRms = [](double a, double b) { return std::abs(a - b) < .01 * b; };
    const auto idle = render(false, noNote);
    const auto reference = render(false, referenceKey);
    const auto tracked = render(false, highKey);
    const auto envelopeIdle = render(true, noNote);
    const auto envelope = render(true, highKey);
    require(idle[0] > .06 && matchesRms(idle[1], idle[0]) && matchesRms(idle[2], idle[0]),
            "no-note control did not produce the steady EQ boost");
    require(matchesRms(tracked[0], idle[0]) && matchesRms(reference[1], idle[1]) && tracked[1] < .75 * reference[1],
            "note pitch did not move the keytracked EQ boost away from the test tone");
    require(matchesRms(envelope[0], envelopeIdle[0]) && envelope[1] < .75 * envelopeIdle[1],
            "note-on did not open the MIDI envelope and move the EQ boost");
    require(matchesRms(envelope[2], envelopeIdle[2]), "note-off did not release the MIDI envelope");
}

} // namespace keytrackHost
