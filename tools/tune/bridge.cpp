#include "../../source/src/Tune.h"

extern "C" __declspec(dllexport)
void tuneWith(const float* x, float* y, int n, const heaven::TuneSettings* settings) {
    heaven::Tune engine;
    engine.prepare(48000);
    for (int i=0; i<n; ++i)
        y[i] = engine.process(x[i], *settings);
}

extern "C" __declspec(dllexport)
void tune(const float* x, float* y, int n, float ms) {
    heaven::TuneSettings settings{ms};
    tuneWith(x, y, n, &settings);
}
