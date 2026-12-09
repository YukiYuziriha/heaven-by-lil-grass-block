// Compares the C++ align engine against golden vectors from the Rust oracle.
// usage: AlignOracleCompare <goldenDir> <name>...
#include "../src/AlignEngine.h"
#include <cstdio>
#include <cstring>
#include <fstream>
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

int main(int argc, char** argv)
{
    if (argc < 3) { std::puts("usage: AlignOracleCompare <goldenDir> <name>..."); return 2; }
    int bad = 0;
    for (int a = 2; a < argc; ++a)
    {
        const std::string base = std::string(argv[1]) + "/" + argv[a];
        unsigned sr = 0, sr2 = 0;
        std::vector<float> g, d, ref;
        if (!readWav(base + "_guide.wav", sr, g) || !readWav(base + "_dub.wav", sr2, d) || !readWav(base + "_aligned.wav", sr2, ref))
        { std::printf("%s: missing files\n", argv[a]); ++bad; continue; }
        std::vector<float> refMap;
        {
            std::ifstream f(base + "_map.f32", std::ios::binary);
            std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
            refMap.resize(b.size() / 4);
            std::memcpy(refMap.data(), b.data(), refMap.size() * 4);
        }
        heaven::align::Result r;
        heaven::align::process(g, d, sr, {}, r);
        double mapMax = 0; size_t mapDiff = 0;
        const size_t nm = std::min(r.map.size(), refMap.size());
        for (size_t i = 0; i < nm; ++i)
        {
            const double e = std::fabs((double) r.map[i] - (double) refMap[i]);
            mapMax = std::max(mapMax, e);
            if (r.map[i] != refMap[i]) ++mapDiff;
        }
        double sigMax = 0, refPeak = 0; size_t exact = 0;
        const size_t ns = std::min(r.output.size(), ref.size());
        for (size_t i = 0; i < ns; ++i)
        {
            sigMax = std::max(sigMax, (double) std::fabs(r.output[i] - ref[i]));
            refPeak = std::max(refPeak, (double) std::fabs(ref[i]));
            if (r.output[i] == ref[i]) ++exact;
        }
        std::printf("%-16s map %zu/%zu (sizes %zu/%zu) maxdiff %.3g | audio exact %zu/%zu maxdiff %.3g (%.1f dB re peak)\n",
                    argv[a], nm - mapDiff, nm, r.map.size(), refMap.size(), mapMax, exact, ns, sigMax,
                    sigMax > 0 ? 20.0 * std::log10(sigMax / std::max(refPeak, 1e-12)) : -999.0);
        if (r.map.size() != refMap.size() || r.output.size() != ref.size()) ++bad;
    }
    return bad;
}
