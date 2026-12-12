#include "../../source/src/Tune.h"

extern "C" __declspec(dllexport)
void tune(float* x, float* y, int n, float ms) {
    heaven::Tune engine;
    engine.prepare(48000);
    for (int i=0; i<n; ++i)
        y[i] = engine.process(x[i], ms);
}
