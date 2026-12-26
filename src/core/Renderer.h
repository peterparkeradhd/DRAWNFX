#pragma once
#include "Model.h"
#include <atomic>
#include <memory>

namespace dfx {

struct Audio {
    std::array<std::vector<float>, 2> ch;
    double sampleRate = 44100.0;
    int size() const { return (int) ch[0].size(); }
};

struct Globals {
    float mix = 1.0f;       // overall wet/dry
    float intensity = 1.0f; // scales the depth of every effect
    double bpm = 120.0;
};

// Renders all regions onto a copy of the original. The original is never modified.
// Samples outside every region are bit-identical to the original.
// Returns false if cancelled.
bool render (const Audio& original, const std::vector<Region>&, const Globals&, Audio& out,
             const std::atomic<bool>* cancel = nullptr);

// Finds the syllable / phrase around a position (used by double-click painting).
void findSyllable (const Audio&, std::int64_t pos, std::int64_t& start, std::int64_t& end);

} // namespace dfx
