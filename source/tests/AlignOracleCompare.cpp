// Compares the C++ align engine against golden vectors from the Rust oracle.
// usage: AlignOracleCompare <goldenDir> <name>...
#include "../src/AlignEngine.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <cstdlib>
#include <string>

static bool readWav(const std::string& path, unsigned& sr, std::vector<float>& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
    if (b.size() < 12) return false;
    size_t p = 12;
    while (p + 8 <= b.size())
    {
        uint32_t sz; std::memcpy(&sz, &b[p + 4], 4);
        if (!std::memcmp(&b[p], "fmt ", 4)) { std::memcpy(&sr, &b[p + 12], 4); }
        if (!std::memcmp(&b[p], "data", 4))
        {
            out.resize(sz / 4);
            std::memcpy(out.data(), &b[p + 8], sz / 4 * 4);
            return true;
        }
        p += 8 + sz + (sz & 1);
    }
    return false;
}

static heaven::align::Settings parseSettings(const std::string& spec)
{
    using namespace heaven::align;
    Settings s;
    auto rng = [](float v) { return v == 1 ? PitchRange::high : v == 2 ? PitchRange::low : PitchRange::normal; };
    std::istringstream in(spec);
    std::string kv;
    while (in >> kv)
    {
        const auto eq = kv.find('=');
        const std::string k = kv.substr(0, eq);
        const float f = std::stof(kv.substr(eq + 1));
        const bool b = f != 0.0f;
        if (k == "time_align") s.timeAlign = b; else if (k == "tight_align") s.tightnessAlignment = f;
        else if (k == "smart") s.smartAlign = b; else if (k == "fewer") s.fewerEdits = b;
        else if (k == "pitch_in_align") s.usePitchInAlignment = b; else if (k == "protect") s.protectTransients = b;
        else if (k == "sens") s.sensitivityTransients = f; else if (k == "maxshift") s.maxTimeShiftSeconds = f;
        else if (k == "dub_range") s.dubRange = rng(f); else if (k == "guide_range") s.guideRange = rng(f);
        else if (k == "pitch_edit") s.pitchEdit = b; else if (k == "tight_pitch") s.tightnessPitch = f;
        else if (k == "strength_pitch") s.strengthPitch = f; else if (k == "offset_pitch") s.offsetPitch = f;
        else if (k == "variation") s.variation = f; else if (k == "filter") s.filterLength = (unsigned) f;
        else if (k == "formants") s.formantsEditing = b; else if (k == "formant_shift") s.formantShift = f;
        else if (k == "level_edit") s.levelEdit = b; else if (k == "tight_level") s.tightnessLevel = f;
        else if (k == "gain_offset") s.levelGainOffset = f; else if (k == "attack") s.attackLevel = f;
        else if (k == "decay") s.decayLevel = f; else if (k == "strength_level") s.strengthLevel = f;
        else if (k == "dub_avg") s.useDubForAverageLevel = b; else if (k == "quality") s.renderQuality = (unsigned) f;
        else if (k == "limiter") s.softLimiting = b;
        else { std::printf("unknown key %s\n", k.c_str()); std::exit(2); }
    }
    return s;
}

// usage: AlignOracleCompare <goldenDir> <variants.txt> <pair>...
int main(int argc, char** argv)
{
    if (argc < 4) { std::puts("usage: AlignOracleCompare <goldenDir> <variants.txt> <pair>..."); return 2; }
    std::ifstream vf(argv[2]);
    std::vector<std::pair<std::string, std::string>> variants;
    for (std::string line; std::getline(vf, line);)
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        const auto sp = line.find(' ');
        variants.push_back({line.substr(0, sp), sp == std::string::npos ? "" : line.substr(sp + 1)});
    }
    int bad = 0;
    for (int a = 3; a < argc; ++a)
    {
        const std::string dir = argv[1], pair = argv[a];
        unsigned sr = 0, s2 = 0;
        std::vector<float> g, d;
        if (!readWav(dir + "/" + pair + "_guide.wav", sr, g) || !readWav(dir + "/" + pair + "_dub.wav", s2, d))
        { std::printf("%s: missing files\n", pair.c_str()); ++bad; continue; }
        for (const auto& [name, spec] : variants)
        {
            const std::string base = dir + "/" + pair + (name == "default" ? "" : "__" + name);
            std::vector<float> ref, refMap;
            if (!readWav(base + "_aligned.wav", s2, ref)) { std::printf("%s %s: no reference\n", pair.c_str(), name.c_str()); ++bad; continue; }
            {
                std::ifstream f(base + "_map.f32", std::ios::binary);
                std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
                refMap.resize(b.size() / 4);
                std::memcpy(refMap.data(), b.data(), refMap.size() * 4);
            }
            heaven::align::Result r;
            heaven::align::process(g, d, sr, parseSettings(spec), r);
            size_t mapDiff = 0, exact = 0;
            double sigMax = 0, refPeak = 0;
            const bool sizes = r.map.size() == refMap.size() && r.output.size() == ref.size();
            for (size_t i = 0; i < std::min(r.map.size(), refMap.size()); ++i) if (r.map[i] != refMap[i]) ++mapDiff;
            const size_t ns = std::min(r.output.size(), ref.size());
            for (size_t i = 0; i < ns; ++i)
            {
                sigMax = std::max(sigMax, (double) std::fabs(r.output[i] - ref[i]));
                refPeak = std::max(refPeak, (double) std::fabs(ref[i]));
                if (r.output[i] == ref[i]) ++exact;
            }
            const bool ok = sizes && mapDiff == 0 && exact == ns;
            std::printf("%-8s %-20s %s  map diff %zu, audio exact %zu/%zu, max err %.3g (%.0f dB re peak)\n", pair.c_str(), name.c_str(),
                        ok ? "EXACT" : "DIFF ", mapDiff, exact, ns, sigMax, sigMax > 0 ? 20.0 * std::log10(sigMax / std::max(refPeak, 1e-12)) : -999.0);
            if (!ok) ++bad;
        }
    }
    return bad;
}
