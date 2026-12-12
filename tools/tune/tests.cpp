#include "../../source/src/Tune.h"
#include <cassert>
#include <cstdio>

int main() {
    for (int rate : {44100, 48000, 96000, 192000}) {
        heaven::Tune engine;
        engine.prepare(rate);
        assert(engine.latency() == rate/100);
        for (int i=0; i<rate; ++i)
            assert(engine.process(i == 0 ? 1.f : 0.f, 0) == (i == rate/100 ? 1.f : 0.f));

        for (float ms : {0.f, 20.f, 400.f}) {
            engine.prepare(rate);
            int crossings = 0;
            float last = 0;
            for (int i=0; i<rate*4; ++i) {
                float x = float(.5*std::sin(6.283185307179586*224.0*i/rate));
                float y = engine.process(x, ms);
                assert(std::isfinite(y) && std::abs(y)<.6f);
                if (i>=rate*3 && last<=0 && y>0) ++crossings;
                last = y;
            }
            assert(std::abs(crossings-220)<=1);
        }

        heaven::Tune right;
        engine.prepare(rate);
        right.prepare(rate);
        unsigned random = 17;
        int i = 0;
        for (int n : {1, 13, 64, 512, 127, 4095, 8191, 32767}) {
            for (int j=0; j<n; ++j, ++i) {
                random = random * 1664525u + 1013904223u;
                float input = float(random >> 8)/8388608.f-1;
                float ms = float(i%401);
                float y = engine.process(input, ms);
                assert(y == right.process(input, ms) && std::isfinite(y) && std::abs(y)<1.5f);
            }
        }
        engine.prepare(rate);
        for (i=0; i<rate; ++i) assert(engine.process(0, 0)==0);
        std::printf("%d Hz OK\n", rate);
    }
}
