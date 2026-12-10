#include "../src/AlignReferenceStore.h"

#include <iostream>

namespace {
using namespace heaven::align;

ReferenceClip clip(std::string id, double beat, float gain) {
    auto audio = std::make_shared<std::vector<float>>(8000, gain);
    for (size_t i = 0; i < audio->size(); ++i)
        (*audio)[i] = (i % 7 == 0 ? -1.0f : 1.0f) * gain;
    return {std::move(id), beat, 2.0, 0.0, 1.0, 8000, std::move(audio),
            {{0.5, 0.35}}};
}

int child(const juce::File& root, const juce::String& group, int number) {
    ReferenceStore store(root);
    ReferenceStore::Snapshot snapshot;
    if (!store.setGroup(group) || !store.read(snapshot) || snapshot.peers.size() != 1
        || snapshot.peers.front().label != "Parent" || snapshot.peers.front().lane.size() != 1)
        return 2;
    const auto source = snapshot.peers.front().lane.front();
    return store.editShared([&](ReferenceLane& lane) {
        auto copy = source;
        copy.id = "copy-" + std::to_string(number);
        copy.beat += 4.0 * number;
        lane.push_back(std::move(copy));
        return true;
    }) ? 0 : 3;
}

int run(const juce::File& root) {
    const auto group = ReferenceStore::newId();
    ReferenceStore writer(root), reader(root), isolated(root);
    const auto own = clip("local-clip", -1.0, 0.15f);
    const auto shared = clip("shared-clip", 0.0, 0.25f);

    auto tree = ReferenceStore::encodeLane({own});
    const auto xml = tree.createXml();
    ReferenceLane state;
    if (!xml || !ReferenceStore::decodeLane(juce::ValueTree::fromXml(*xml), state) || state.size() != 1
        || state.front().sourceWarp != own.sourceWarp || *state.front().samples != *own.samples) return 4;
    tree.getChildWithName("Audio").setProperty("data", "corrupt", nullptr);
    if (ReferenceStore::decodeLane(tree, state) || state.size() != 1) return 5;

    if (writer.setGroup("../wrong")) return 60;
    if (!writer.setGroup(group)) return 61;
    if (!reader.setGroup(group)) return 62;
    if (!isolated.setGroup(ReferenceStore::newId())) return 63;
    if (!writer.seedSharedIfMissing({shared})) return 64;
    if (!writer.publishLocal({own}, "Parent")) return 65;

    ReferenceStore::Snapshot snapshot;
    if (!isolated.read(snapshot) || !snapshot.shared.empty() || !snapshot.peers.empty()) return 7;
    if (!reader.read(snapshot) || snapshot.shared.size() != 1 || snapshot.peers.size() != 1
        || snapshot.peers.front().id != writer.instanceId()) return 8;
    if (writer.editShared([&](ReferenceLane& lane) { lane.push_back(clip("overlap", 1.0, 0.1f)); return true; })
        || !reader.read(snapshot) || snapshot.shared.size() != 1) return 17;

    const auto executable = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName();
    juce::ChildProcess first, second;
    const auto flags = juce::ChildProcess::wantStdOut | juce::ChildProcess::wantStdErr;
    if (!first.start({executable, "--worker", root.getFullPathName(), group, "1"}, flags)
        || !second.start({executable, "--worker", root.getFullPathName(), group, "2"}, flags)) return 9;
    if (!first.waitForProcessToFinish(10000) || !second.waitForProcessToFinish(10000)) return 10;
    if (first.getExitCode() != 0 || second.getExitCode() != 0) return 11;

    if (!reader.seedSharedIfMissing({}) || !reader.read(snapshot) || snapshot.shared.size() != 3
        || snapshot.peers.size() != 1) return 12;
    for (const auto& added : snapshot.shared) {
        if (added.id.starts_with("copy-") && *added.samples != *own.samples) return 13;
    }

    const auto dir = root.getChildFile(group);
    const auto peerPath = dir.getChildFile("local-" + writer.instanceId() + ".xml");
    const auto stale = dir.getChildFile("local-" + ReferenceStore::newId() + ".xml");
    if (!peerPath.copyFileTo(stale) || !stale.setLastModificationTime(juce::Time::getCurrentTime() - juce::RelativeTime::minutes(1))
        || !writer.heartbeat() || !reader.read(snapshot) || snapshot.peers.size() != 1 || stale.existsAsFile()) return 14;
    if (!peerPath.deleteFile() || writer.heartbeat() || !writer.publishLocal({own}, "Parent")) return 16;
    if (!writer.setGroup({}) || !reader.read(snapshot) || !snapshot.peers.empty() || snapshot.shared.size() != 3
        || dir.findChildFiles(juce::File::findFiles, false, "*.pcm").size() != 2) return 15;
    return 0;
}
}

int main(int argc, char** argv) {
    if (argc == 5 && std::string(argv[1]) == "--worker")
        return child(juce::File(argv[2]), argv[3], juce::String(argv[4]).getIntValue());
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
        .getChildFile("HEAVEN-align-store-test-" + ReferenceStore::newId());
    if (!root.createDirectory().wasOk()) return 1;
    const auto result = run(root);
    root.deleteRecursively();
    if (result != 0) std::cerr << "Reference store regression " << result << " failed\n";
    return result;
}
