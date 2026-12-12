#include "../../source/src/Tune.h"

static heaven::Tune engine;
static heaven::TuneSettings settings;
static float samples[4096];

extern "C" {
unsigned prepare(float retune, float hold, float amount, float flex, float humanize,
                 float reference, float transpose, unsigned notes, float impact, float tail) {
    engine.prepare(48000);
    settings = {retune, hold, amount, flex, humanize, reference, transpose, notes, impact, tail};
    return reinterpret_cast<unsigned>(samples);
}

void process(unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        samples[i] = engine.process(samples[i], settings);
}
}
