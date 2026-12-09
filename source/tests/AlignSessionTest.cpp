// Drives align::Session like the host would: capture a golden pair block by block, wait for the
// worker, then play back and compare with the Rust oracle's aligned render. Output must be exact.
#include "../src/AlignSession.h"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

static bool readWav(const std::string& path, unsigned& sr, std::vector<float>& out)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
    size_t p = 12;
    while (p + 8 <= b.size())
    {
        uint32_t sz; std::memcpy(&sz, &b[p + 4], 4);
        if (!std::memcmp(&b[p], "fmt ", 4)) std::memcpy(&sr, &b[p + 12], 4);
        if (!std::memcmp(&b[p], "data", 4)) { out.resize(sz / 4); std::memcpy(out.data(), &b[p + 8], sz / 4 * 4); return true; }
        p += 8 + sz + (sz & 1);
    }
    return false;
}

int main(int argc, char** argv)
{
    if (argc < 3) return 2;
    int bad = 0;
    for (int a = 2; a < argc; ++a)
    {
        const std::string base = std::string(argv[1]) + "/" + argv[a];
        unsigned sr = 0, s2 = 0;
        std::vector<float> g, d, ref;
        if (!readWav(base + "_guide.wav", sr, g) || !readWav(base + "_dub.wav", s2, d) || !readWav(base + "_aligned.wav", s2, ref)) { ++bad; continue; }
        const int block = 480 + 37 * a; // awkward block sizes on purpose
        const int64_t startPos = 123456;
        heaven::align::Session s;
        s.prepare(sr, 4096);
        s.arm();
        const float* o1 = nullptr; const float* o2 = nullptr;
        for (size_t i = 0; i < g.size(); i += (size_t) block)
        {
            const int n = (int) std::min<size_t>((size_t) block, g.size() - i);
            const float* dub[2] = {d.data() + i, d.data() + i};
            const float* gd[2] = {g.data() + i, g.data() + i};
            s.process(dub, 2, gd, 2, n, true, startPos + (int64_t) i, o1, o2);
        }
        { const float* dub[2] = {d.data(), d.data()}; s.process(dub, 2, nullptr, 0, 16, false, startPos + (int64_t) g.size(), o1, o2); } // transport stop
        s.waitIdle();
        bool ok = s.state() == heaven::align::Session::State::ready;
        size_t exact = 0, total = 0;
        if (ok)
        {
            std::vector<float> got(ref.size(), 0.0f);
            for (size_t i = 0; i < ref.size(); i += (size_t) block)
            {
                const int n = (int) std::min<size_t>((size_t) block, ref.size() - i);
                const float* dub[2] = {d.data() + i, d.data() + i};
                if (s.process(dub, 2, nullptr, 0, n, true, startPos + (int64_t) i, o1, o2))
                    std::memcpy(got.data() + i, o1, (size_t) n * 4);
            }
            for (size_t i = 0; i < ref.size(); ++i) { ++total; if (got[i] == ref[i]) ++exact; }
            ok = exact == total;
            auto t = s.take();
            std::printf("%-16s state=ready exact %zu/%zu mean %.1f ms max %.1f ms voiced %.0f%%\n", argv[a], exact, total,
                        t->meanShiftMs, t->maxShiftMs, t->voicedPercent);
        }
        else std::printf("%-16s state=%d (expected ready)\n", argv[a], (int) s.state());
        if (!ok) ++bad;
    }
    return bad;
}
