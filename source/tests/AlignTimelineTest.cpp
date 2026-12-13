#include "../src/AlignTimeline.h"
#include "../src/AlignTempoMap.h"

#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace heaven::align;

constexpr unsigned rate = 48000;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool near(double actual, double expected) {
    return std::abs(actual - expected) < 1e-8;
}

const auto secondsPerBeat = [](double beat) { return beat; };

std::shared_ptr<const std::vector<float>> tone(int frames, double frequency, int start = 0) {
    auto signal = std::make_shared<std::vector<float>>(size_t(frames), 0.0f);
    for (int i = start; i < frames; ++i)
        (*signal)[size_t(i)] = float(0.35 * std::sin(i * (2.0 * std::numbers::pi * frequency / rate)));
    return signal;
}

void testEditing() {
    const auto source = tone(rate * 4, 192.0);
    ReferenceLane lane;
    check(addReferenceClip(lane, {"first", -2.0, 4.0, 0.0, 4.0, rate, source, {{2.0, 1.0}}}),
        "could not place a valid warped clip");
    check(addReferenceClip(lane, {"first/split", -0.5, 1.0, 0.0, 1.0, rate, source}),
        "could not insert an overlapping clip");
    check(lane.size() == 3 && lane[1].id == "first/split" && lane[2].id != lane[1].id,
        "replacement did not leave two uniquely identified fragments");
    check(near(lane[0].sourceDuration, 0.75) && near(lane[2].sourceOffset, 1.75)
        && near(lane[2].sourceDuration, 2.25), "replacement cut the wrong source positions");
    check(lane[0].samples == source && lane[2].samples == source, "a trim copied the source samples");
    check(findReferenceClip(lane, -0.5) == &lane[1] && !findReferenceClip(lane, 2.0),
        "clip lookup violated the half-open interval");
    check(moveReferenceClip(lane, "first/split", 2.0), "move failed");
    check(lane.size() == 3 && lane.back().beat == 2.0, "move did not preserve the clip at its new position");
    eraseReferenceRange(lane, -10.0, 2.25);
    check(lane.size() == 1 && near(lane[0].beat, 2.25)
        && near(lane[0].sourceOffset, 0.25), "range deletion trimmed the wrong side");

    const ReferenceClip warped{"warp", 2.0, 4.0, 0.0, 4.0, rate, source, {{1.0, 0.5}, {3.0, 3.5}}};
    const auto trimmed = referenceSlice(warped, 2.75, 4.5);
    check(trimmed.sourceWarp.size() == 1 && near(trimmed.sourceWarp[0].first, 0.25)
        && near(sourceSecondsAt(trimmed, 1.5), 2.375), "cropping did not preserve the internal warp");
    const ReferenceClip linear{"linear", 1.0, 4.0, 0.0, 4.0, rate, source};
    const auto half = referenceSlice(linear, 2.0, 3.0);
    const auto restored = resizeReferenceClip(half, 1.0, 5.0);
    check(validReferenceClip(restored) && restored.samples == source && near(restored.sourceOffset, 0.0)
        && near(restored.sourceDuration, 4.0) && near(restored.beats, 4.0), "extension did not restore original audio");
    const auto restoredWarp = resizeReferenceClip(trimmed, warped.beat, warped.beat + warped.beats);
    check(validReferenceClip(restoredWarp) && restoredWarp.samples == source
        && near(sourceSecondsAt(restoredWarp, 1.0), 0.5) && near(sourceSecondsAt(restoredWarp, 3.0), 3.5),
        "extending the split clip changed the source timing of hidden audio");
    const auto stretched = stretchReferenceClip(warped, 1.0, 9.0);
    check(validReferenceClip(stretched) && near(stretched.sourceDuration, 4.0)
        && near(stretched.sourceWarp[0].first, 2.0) && near(sourceSecondsAt(stretched, 2.0), 0.5),
        "stretch changed source audio or misplaced a warp marker");
    auto withAlignment = linear;
    withAlignment.beats = 2.0;
    withAlignment.sourceDuration = 2.0;
    withAlignment.sourceOffset = 1.0;
    withAlignment.useAligned = withAlignment.versionOverride = true;
    withAlignment.aligned = std::make_shared<ReferenceClip>(ReferenceClip{"render", 0.0, 2.0, 0.0, 2.0,
        rate, tone(rate * 2, 220.0)});
    const auto alignedSlice = referenceSlice(withAlignment, 1.5, 2.5);
    check(validReferenceClip(alignedSlice) && alignedSlice.useAligned && alignedSlice.aligned
        && near(alignedSlice.aligned->sourceOffset, 0.5), "split replaced the selected aligned audio");
    const auto alignedTrim = resizeReferenceClip(withAlignment, 1.5, 2.5);
    check(validReferenceClip(alignedTrim) && alignedTrim.useAligned && alignedTrim.versionOverride && alignedTrim.aligned
        && near(alignedTrim.aligned->sourceOffset, 0.5), "trim replaced the selected aligned audio");
    const auto beyondRender = resizeReferenceClip(withAlignment, 0.5, 2.5);
    check(validReferenceClip(beyondRender) && !beyondRender.aligned && !beyondRender.versionOverride,
        "an extension beyond the aligned recording retained an unusable override");
    auto invalid = warped;
    invalid.sourceWarp.emplace_back(3.2, 0.9);
    check(!addReferenceClip(lane, std::move(invalid)), "a nonmonotone source warp was accepted");
}

void testJoinAndCrossfade() {
    const auto source = tone(rate * 4, 192.0);
    const auto right = tone(rate * 4, 320.0);
    ReferenceLane lane{{"first", 1.0, 1.0, 0.0, 1.0, rate, source},
                       {"second", 3.0, 1.0, 2.0, 1.0, rate, source}};
    lane.back().rightSamples = right;
    check(joinReferenceClips(lane, {"first", "second"}) && lane.size() == 1, "could not join clips");
    const auto& joined = lane.front();
    check(joined.container && near(joined.beat, 1.0) && near(joined.beats, 3.0) && joined.events.size() == 2,
        "join did not retain the clip positions");
    check(near(joined.events[1].beat, 2.0) && joined.events[1].rightSamples == right,
        "join moved an event or discarded stereo backing");
    const auto rendered = renderReferenceStereo(lane, 1.0, 4.0, rate, secondsPerBeat);
    check(rendered.first.size() == rate * 3 && rendered.second.size() == rate * 3
        && std::all_of(rendered.first.begin() + rate, rendered.first.begin() + rate * 2,
            [](float sample) { return sample == 0.0f; }), "join did not retain silence between clips");

    const ReferenceLane touching{{"a", 1.0, 1.0, 0.0, 1.0, rate, source},
                                 {"b", 2.0, 1.0, 1.0, 1.0, rate, source}};
    const auto shape = referenceFadeEnvelopes(touching);
    check(shape[0].end > 2.0 && shape[1].start < 2.0 && near(shape[0].outStart, shape[1].start)
        && near(shape[0].end, shape[1].inEnd), "crossfade did not use complementary overlap");
    check(referenceGridStep(160.0, 1.0, 4) < referenceGridStep(15.0, 1.0, 4),
        "zooming in did not expose a finer snap interval");
}

void testSelection() {
    const auto source = tone(rate * 2, 200.0);
    const ReferenceLane lane{{"source", 1.0, 2.0, 0.0, 2.0, rate, source}};
    auto stereoClip = lane.front();
    stereoClip.rightSamples = tone(rate * 2, 370.0);
    const auto stereoSlice = referenceSlice(stereoClip, 1.5, 2.5);
    check(stereoSlice.rightSamples == stereoClip.rightSamples, "slice lost the right channel");
    const auto stereo = renderReferenceStereo({stereoClip}, 1.0, 3.0, rate, secondsPerBeat);
    check(stereo.first == *source && stereo.second == *stereoClip.rightSamples,
        "stereo rendering changed or discarded a channel");
    auto broken = stereoClip;
    broken.rightSamples = tone(3, 100.0);
    check(!validReferenceClip(broken), "mismatched stereo channel lengths accepted");
    const auto full = renderReference(lane, 0.0, 4.0, rate, secondsPerBeat);
    check(full.size() == size_t(rate * 4), "the export used an incorrect sample count");
    check(std::equal(source->begin(), source->end(), full.begin() + rate), "dry-rate export changed samples");
    const auto silence = [](float sample) { return sample == 0.0f; };
    check(std::all_of(full.begin(), full.begin() + rate, silence)
        && std::all_of(full.begin() + rate * 3, full.end(), silence), "gaps did not render as silence");
    const auto selected = renderReference(lane, 0.75, 1.25, rate, secondsPerBeat);
    check(selected.size() == size_t(rate / 2) && std::equal(selected.begin(), selected.end(), full.begin() + rate * 3 / 4),
        "a cropped render did not exactly match the timeline audio");
    check(renderReference({}, 1.0, 0.0, rate, secondsPerBeat).empty(), "backward selection was accepted");
}

void testTempo() {
    const auto source = tone(rate * 2, 200.0);
    const ReferenceLane lane{{"tone", 0.0, 2.0, 0.0, 2.0, rate, source}};
    const auto halfSpeed = [](double beat) { return beat * 2.0; };
    const auto stretched = renderReference(lane, 0.0, 2.0, rate, halfSpeed);
    check(stretched.size() == size_t(rate * 4) &&
        std::all_of(stretched.begin(), stretched.end(), [](float x) { return std::isfinite(x); }),
        "the stretch has an invalid duration or sample");
    const auto selected = renderReference(lane, 0.5, 1.0, rate, halfSpeed);
    check(selected.size() == rate && std::equal(selected.begin(), selected.end(), stretched.begin() + rate),
        "an excerpt changed how the stretch was processed");
    int upcrossings = 0;
    for (unsigned i = rate + 1; i < rate * 2; ++i)
        if (stretched[i - 1] <= 0.0f && stretched[i] > 0.0f) ++upcrossings;
    check(upcrossings >= 192 && upcrossings <= 208, "time stretch changed the tone's pitch");

    const auto secondBeat = tone(rate * 2, 200.0, rate);
    const ReferenceLane eventLane{{"event", 0.0, 2.0, 0.0, 2.0, rate, secondBeat}};
    const auto tempoChange = [](double beat) { return beat < 1.0 ? 1.5 * beat : 1.5 + 0.5 * (beat - 1.0); };
    const auto retimed = renderReference(eventLane, 0.0, 2.0, rate, tempoChange);
    check(retimed.size() == rate * 2, "nonuniform map changed the total duration");
    const auto peak = [&](double first, double last) {
        float result = 0.0f;
        for (auto i = size_t(first * rate); i < size_t(last * rate); ++i) result = std::max(result, std::abs(retimed[i]));
        return result;
    };
    check(peak(1.05, 1.35) < 0.01f && peak(1.6, 1.9) > 0.15f,
        "a tempo change did not move the audio event with its musical position");
}

void testObservedTempoMap() {
    TempoMap clock;
    check(near(clock.secondsAt(2.0), 1.0), "the pre-observation map has the wrong default tempo");
    for (int i = 0; i < 16; ++i) {
        const auto beat = i / 4.0;
        clock.observe({beat, beat * 0.5, 120.0});
    }
    check(clock.observations().size() == 1, "constant clock blocks were stored as tempo changes");
    clock.observe({4.0, 2.0, 60.0});
    clock.observe({6.0, 4.0, 90.0});
    check(clock.observations().size() == 3 && near(clock.secondsAt(5.0), 3.0)
        && near(clock.secondsAt(7.5), 5.0) && near(clock.secondsAt(-2.0), -1.0),
        "the tempo map did not interpolate or extrapolate by the observed tempo");

    // The host seeks back to a known boundary after changing its tempo. Later observations
    // describe the old timeline and must not bend this section back towards its old duration.
    clock.observe({4.0, 2.0, 240.0});
    check(clock.observations().size() == 2 && near(clock.secondsAt(5.0), 2.25)
        && near(clock.secondsAt(6.0), 2.5), "tempo replacement after seeking kept stale future timing");
    clock.observe({6.0, 2.5, 240.0});
    clock.observe({3.0, 1.5, 120.0});
    check(clock.observations().size() == 2 && near(clock.secondsAt(3.0), 1.5),
        "seeking into an unchanged tempo inserted another point");

    TempoMap edited;
    edited.observe({0.0, 0.0, 120.0});
    edited.observe({4.0, 2.0, 90.0});
    edited.observe({3.0, 1.5, 60.0});
    check(edited.observations().size() == 2 && near(edited.secondsAt(3.5), 2.0)
        && near(edited.secondsAt(4.0), 2.5), "inserting an earlier tempo change kept a stale successor");
}
} // namespace

int main() {
    try {
        testEditing();
        testJoinAndCrossfade();
        testSelection();
        testTempo();
        testObservedTempoMap();
        std::cout << "Align timeline editing, cropped export and tempo stretch passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
